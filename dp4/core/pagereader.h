// pagereader.h - a unit's edit fields as the DP/4 OS 1.15 shows them, from the OS's own code, without
// touching the running machine.
//
// The OS draws an edit page with its page drawer ($A7B6 [V]): per field, the name string from the data ROM
// ($B390), then <88 k> <88 07> <89 07> and the value ($A83B/$A870, one printer per field type). Driving the
// real panel through every field takes the OS ~0.1-0.3 s a field (the panel link sends one byte a timer tick,
// and the unit's preset is marked edited). Instead, PageReader runs $A7B6 on a side 6803 (hd6303 bare mode:
// no interrupts) over a copy of the machine's 32 KB RAM, with the OS and data ROMs mapped as on the board:
//   - the byte sender is cut at $B41D, after its filter and before the ring and the 2-tick wait after $8C,
//     and each byte goes to a Panel (panel.h) instead;
//   - $CBBD (the converter that sends an edited value to the ESP, called for the field being edited) returns
//     at once;
//   - per field, the bytes of its name and of its value are told apart by where the CPU is: the name is what
//     $A84F (JSR $B390) prints, the value what follows $A870.
// The page then holds exactly what the OS would put on the LCD. A field costs a few thousand instructions.
//
// The edit context comes from the unit's struct as the OS keeps it ($510D + u*$3C [V], set up at $96F3;
// u = 0-3 the units A-D, u = 4 the configuration at $51FD, whose field 0 is the source count and whose
// fields include the units' "(b)ypass (k)ill" flags at $497E-$4981; SysEx unit 4 addresses the same fields):
//   +$09 the field list (pointers to 13-byte records), +$0B the last field number, +$11 the field last
//   edited, +$1E the base of the unit's values. Records [V $A7CF-$A8C0, $B679-$B78F]:
//   byte 0 bit 6 = on the page of the field before, bit 7 = more fields on this page; byte 1 = type (bit 6 =
//   read only); bytes 2-3 = min, max (types 1 and 3 signed; 6 and $12: a 16-bit max; 4, $11, $15: a
//   pointer to a table whose byte 3 is the max); bytes 4-5 = the value's offset from the base.
//
// Allocation-free after construction; not thread-safe (one owner).
#pragma once
#include "panel.h"
#include "../../ensoniq/cpu6303/hd6303.hpp"
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace dp4 {

class PageReader {
public:
	static constexpr int kRam = 0x8000;

	struct Field {
		bool ok = false;
		int number = 0;            // the field number (0 = the algorithm)
		int type = 0;              // record byte 1 without the read-only bit
		bool read_only = false;
		bool wide = false;         // a 16-bit value
		int min = 0, max = 0;      // the values the OS accepts (SysEx parameter change, $B679)
		int value = 0;             // the value now, from RAM
		uint16_t value_addr = 0;   // CPU address of the value
		int page_first = 0;        // the first field on its page
		int on_page = 0;           // its place on the page (0-6)
		char name[33] = {};        // the OS's own text for the field's name, as on the LCD, spaces collapsed
		char text[33] = {};        // the value as printed (spaces collapsed)
		char shown[48] = {};       // the field as the page shows it, read in display order (layout() below); on a
		                           // page of fields without names of their own (e.g. four levels under one
		                           // title): "<the first field's name> <place on the page>: <value>"
		char lcd[33] = {};         // the whole page as the LCD shows it
		// the same page in parts (parts() below):
		char own[33] = {};         // the field's own name: what its name string prints, less the unit of the
		                           // value before it and a trailing '=' or ':' ("Decay", "Ref1 Time", "Level")
		char reading[33] = {};     // its value with the unit printed after it ("0.75 sec", "4ms", "+01dB")
		char title[33] = {};       // the page's lines no value is on ("Room" over "Decay=0.75 sec"), or ""
		int follows = -1;          // the place on the page of the field whose value this one's goes straight on
		                           // from, or -1 ("Time=   0." + "00" + " ms": the fine part of a delay time)
	};

	struct Unit {
		bool ok = false;
		int algorithm = -1;        // field 0's value
		int last = -1;             // the last field number
	};

	PageReader(const uint8_t *os32k, const uint8_t *data128k) : bus_{this}, cpu_(bus_, hd6303::Variant::MC6801), os_(os32k), data_(data128k) {
		cpu_.bare = true;
	}

	// Take a RAM image (32 KB, as Machine::ram_at gives it) for the following calls.
	void load(const uint8_t *ram) { std::memcpy(ram_, ram, kRam); }

	// u = 0-3: units A-D; 4: the configuration (algorithm = field 0, the number of sources - 1)
	Unit unit(int u) const {
		Unit r;
		if (u < 0 || u > 4) return r;
		const uint16_t s = ustruct(u);
		const uint16_t base = rd16(uint16_t(s + 0x1e));
		r.last = rd(uint16_t(s + 0x0b));
		r.algorithm = rd(base);
		r.ok = rd16(uint16_t(s + 0x09)) >= 0x8000 && r.last < 64;
		return r;
	}

	// The number of unit u's field whose value lives at `addr`, or -1: e.g. find_field(4, 0x497E + v) for
	// the configuration's "(b)ypass (k)ill" field of unit v (0 = b, 1 = k). No drawing.
	int find_field(int u, uint16_t addr) const {
		const Unit un = unit(u);
		if (!un.ok) return -1;
		const uint16_t s = ustruct(u);
		const uint16_t list = rd16(uint16_t(s + 0x09)), base = rd16(uint16_t(s + 0x1e));
		for (int f = 0; f <= un.last; f++) {
			const uint16_t rec = rd16(uint16_t(list + 2 * f));
			if (rec >= 0x8000 && uint16_t(base + rd16(uint16_t(rec + 4))) == addr) return f;
		}
		return -1;
	}

	static constexpr int kAlgorithms = 62;   // the OS's algorithm table ($CECB [V $8CAE])

	// Point unit u of the RAM copy at algorithm a, as the OS sets a unit up for it ($96F3): the field list and
	// last field number from the algorithm's descriptor ($CECB + 2a: +4 the list, +6 the last field), the
	// algorithm number at the unit's base, and (least) every field's value at its least. For reading any
	// algorithm's fields without loading it (a catalog), or a unit's values written in from a record
	// (catalog.h predict_*, least = false); the copy then no longer stands for the machine until the next
	// load(). False if a is not an algorithm or the unit has no struct.
	bool set_algorithm(int u, int a, bool least = true) {
		if (u < 0 || u > 3 || a < 0 || a >= kAlgorithms) return false;
		const uint16_t d = rd16(uint16_t(0xcecb + 2 * a));
		const uint16_t list = rd16(uint16_t(d + 4));
		const int last = rd(uint16_t(d + 6));
		if (d < 0x8000 || list < 0x8000 || last >= 64) return false;
		const uint16_t s = ustruct(u);
		const uint16_t base = rd16(uint16_t(s + 0x1e));
		if (base < 0x4000) return false;
		wr16(uint16_t(s + 0x09), list);
		wr(uint16_t(s + 0x0b), uint8_t(last));
		wr(uint16_t(s + 0x11), 1);
		wr(base, uint8_t(a));
		for (int f = 1; f <= last && least; f++) {
			const uint16_t rec = rd16(uint16_t(list + 2 * f));
			if (rec < 0x8000) continue;
			Field o;
			o.type = rd(uint16_t(rec + 1)) & 0xbf;
			range(rec, &o);
			const uint16_t at = uint16_t(base + rd16(uint16_t(rec + 4)));
			const int v = o.max >= o.min ? o.min : 0;
			if (o.type == 0x06 || o.type == 0x12) wr16(at, uint16_t(v));
			else wr(at, uint8_t(v));
		}
		return true;
	}
	// Set field f of unit u to v in the RAM copy (as a SysEx parameter change would store it; no range check).
	bool set_value(int u, int f, int v) {
		const Unit un = unit(u);
		if (!un.ok || f < 0 || f > un.last) return false;
		const uint16_t s = ustruct(u);
		const uint16_t rec = rd16(uint16_t(rd16(uint16_t(s + 0x09)) + 2 * f));
		if (rec < 0x8000) return false;
		const int t = rd(uint16_t(rec + 1)) & 0xbf;
		const uint16_t at = uint16_t(rd16(uint16_t(s + 0x1e)) + rd16(uint16_t(rec + 4)));
		if (t == 0x06 || t == 0x12) wr16(at, uint16_t(v));
		else wr(at, uint8_t(v));
		return true;
	}
	// The algorithm's name as the OS lists it ($CF4A: a width, a count, then the names), or "".
	void algorithm_name(int a, char out[17]) const {
		out[0] = 0;
		const int width = rd(0xcf49), count = rd(0xcf4a);
		if (a < 0 || a >= count || width <= 0 || width > 16) return;
		int n = 0;
		for (int i = 0; i < width; i++) out[n++] = char(rd(uint16_t(0xcf4b + a * width + i)));
		while (n > 0 && out[n - 1] == ' ') n--;
		out[n] = 0;
	}

	// Field f of unit u: its record, its value now, and the OS's drawing of its page.
	bool field(int u, int f, Field *out) {
		*out = Field();
		Unit un = unit(u);
		if (!un.ok || f < 0 || f > un.last) return false;
		const uint16_t s = ustruct(u);
		const uint16_t list = rd16(uint16_t(s + 0x09)), base = rd16(uint16_t(s + 0x1e));
		const uint16_t rec = rd16(uint16_t(list + 2 * f));
		if (rec < 0x8000) return false;
		Field &o = *out;
		o.number = f;
		const uint8_t t = rd(uint16_t(rec + 1));
		o.type = t & 0xbf;
		o.read_only = (t & 0x40) != 0;
		o.wide = o.type == 0x06 || o.type == 0x12;
		o.value_addr = uint16_t(base + rd16(uint16_t(rec + 4)));
		o.value = o.wide ? rd16(o.value_addr) : rd(o.value_addr);
		range(rec, &o);
		if (o.type == 0x01 || o.type == 0x03) o.value = int8_t(o.value);
		// the page: back to the field that starts it
		int first = f;
		while (first > 0 && (rd(rd16(uint16_t(list + 2 * first))) & 0x40)) first--;
		o.page_first = first;
		o.on_page = f - first;
		if (o.on_page > 6) return false;
		if (!draw(u, f)) return false;
		const Mark &m = marks_[o.on_page];
		if (!m.seen) return false;
		copy_text(m.name_from, m.name_to, o.name);
		copy_text(m.value_from, m.value_to, o.text);
		bool unnamed = false;
		for (const Mark &k : marks_) {
			if (!k.seen) continue;
			char nm[33];
			copy_text(k.name_from, k.name_to, nm);
			unnamed = unnamed || nm[0] == 0;
		}
		if (unnamed && marks_[0].seen) {
			char first[33];
			copy_text(marks_[0].name_from, marks_[0].name_to, first);
			std::snprintf(o.shown, sizeof o.shown, "%s %d: %s", first, o.on_page + 1, o.text);
		} else {
			shown_text(o.on_page, o.shown);
		}
		o.follows = parts(o.on_page, o.own, o.reading, o.title);
		std::memcpy(o.lcd, panel_.lcd, 32);
		o.lcd[32] = 0;
		o.ok = true;
		return true;
	}

	// Meters: the expanders' and gates' GainChange, a type-9 field (read only, no value in RAM) whose record +2
	// is the OS's meter routine $A618 [V]. While its page is up the OS reads GPR $BF from the unit's ESP every
	// fourth pass of its unit task ($CB37: the host read at $C65A leaves the register's top two bytes in
	// $E5/$E6), works out a step from them through a data-ROM table ($CB58-$CB82, bank 10, one table for the
	// records at $E8C3 and two for $E8CE) into $5039, and prints it ($A621): a bar of the step on line 2, and on
	// line 1, after the name, the most steps since its last print, as dB, printed every eighth read [V $A618-
	// $A656; seen on the machine: "GainChange -20dB" with GPR $BF = $0DC056]. meter() runs those two pieces of
	// the OS on gpr, a value of that register: the field's page as the drawer leaves it, the step, then the
	// routine with nothing held, so the dB it prints is the value's own. out: that text ("-20dB"), spaces
	// collapsed. False if field f of unit u is not a meter.
	static constexpr uint16_t kMeterRoutine = 0xa618;
	bool is_meter(int u, int f) const { return meter_record(u, f) != 0; }
	bool meter(int u, int f, int32_t gpr, char out[17]) {
		out[0] = 0;
		const uint16_t rec = meter_record(u, f);
		if (!rec || !draw(u, f)) return false;
		// $CB58: the table's bank, B and $E5/$E6 the register's top two bytes, X the record (pulled at $CB60, as
		// $CB4D pushed it); stops once the step is in $5039
		zp_[0xe5] = uint8_t(uint32_t(gpr) >> 16);
		zp_[0xe6] = uint8_t(uint32_t(gpr) >> 8);
		cpu_.sp = 0x00ff;
		push16(rec);
		if (!call(0xcb58, 0xcb85)) return false;
		// $A621: nothing held ($509E = 0: print now; $509F = 0: no most yet), the field being edited ($4F08, which
		// $A661 checks) the meter's
		wr(0x509e, 0), wr(0x509f, 0);
		wr16(0x4f08, rec);
		cpu_.sp = 0x00ff;
		push16(kSentinel);
		if (!call(0xa621, kSentinel)) return false;
		int n = 0;
		for (int i = 11; i < 16; i++)   // line 1 from $0B, where $A621 prints it
			if (panel_.lcd[i] != ' ') out[n++] = panel_.lcd[i];
		out[n] = 0;
		return n > 0;
	}

#ifdef PAGEREADER_DEBUG
	// after field(): each LCD cell as owner digit (name) / letter a-g (value) / '.' none
	void debug_owners(char out[33]) const {
		Cell c[32];
		layout(c);
		for (int i = 0; i < 32; i++) out[i] = c[i].owner < 0 ? '.' : char((c[i].value ? 'a' : '0') + c[i].owner);
		out[32] = 0;
	}
#endif

private:
	struct Bus {
		PageReader *r;
		uint8_t read(uint16_t a) { return r->rd(a); }
		void write(uint16_t a, uint8_t v) { r->wr(a, v); }
		uint8_t port_in(int) { return 0xff; }
		void port_out(int, uint8_t, uint8_t) {}
		void sci_tx(uint8_t) {}
		bool irq1() { return false; }
	};
	struct Mark { bool seen = false; int name_from = 0, name_to = 0, value_from = 0, value_to = 0; };

	static uint16_t ustruct(int u) { return uint16_t(0x510d + u * 0x3c); }

	uint8_t rd(uint16_t a) const {
		if (a >= 0x8000) return os_[a - 0x8000];
		if (a >= 0x6000) return ram_[((port1_ & 3) << 13) | (a - 0x6000)];
		if (a >= 0x4000) return ram_[a - 0x4000];
		if (a >= 0x2000) return data_[((latch_ & 0x0f) << 13) | (a - 0x2000)];
		if (a < 0x100) return zp_[a];
		if (a == 0x1800) return 0x02;   // ACIA: transmitter empty
		return 0xff;
	}
	uint16_t rd16(uint16_t a) const { return uint16_t(rd(a) << 8 | rd(uint16_t(a + 1))); }
	void wr(uint16_t a, uint8_t v) {
		if (a >= 0x8000) return;
		if (a >= 0x6000) { ram_[((port1_ & 3) << 13) | (a - 0x6000)] = v; return; }
		if (a >= 0x4000) { ram_[a - 0x4000] = v; return; }
		if (a < 0x100) { zp_[a] = v; if (a == 0x02) port1_ = v; return; }
		if (a == 0x0600) { latch_ = v; return; }
		if (a == 0x1801) { put(v); return; }   // the direct sender ($B385)
	}

	void range(uint16_t rec, Field *o) const {
		const int t = o->type;
		const uint8_t lo = rd(uint16_t(rec + 2)), hi = rd(uint16_t(rec + 3));
		switch (t) {
		case 0x08: o->min = 0, o->max = 1; break;
		case 0x04: case 0x11: case 0x15: o->min = 0, o->max = rd(uint16_t(rd16(uint16_t(rec + 2)) + 3)); break;
		case 0x0d: o->min = 0, o->max = 0x88; break;
		case 0x0f: o->min = 0, o->max = 0x67; break;
		case 0x00: case 0x02: case 0x07: case 0x0a: case 0x0e: case 0x10: case 0x13: case 0x14: o->min = 0, o->max = hi; break;
		case 0x01: case 0x03: o->min = int8_t(lo), o->max = int8_t(hi); break;
		case 0x06: o->min = 0, o->max = lo << 8 | hi; break;
		case 0x12: o->min = 0, o->max = lo << 8 | hi; break;   // the OS also wants the value above $63 [V $B769]
		default: o->min = 0, o->max = -1; break;               // 9, $0C: not settable; others: refused (error 6)
		}
	}

	void put(uint8_t b) {
		if (nbytes_ < int(sizeof bytes_)) bytes_[nbytes_++] = b;
		panel_.rx(b);
	}

	// Run the page drawer for field f of unit u. False if it did not come back.
	bool draw(int u, int f) {
		const uint16_t s = ustruct(u);
		// the context $96F3 sets up for the unit, with the field to draw in $BD
		std::memset(zp_, 0, sizeof zp_);
		port1_ = 0, latch_ = 0;
		ram_[0x4ef9 - 0x4000] = uint8_t(u);
		wr16(0x4f04, uint16_t(s + 0x11));
		wr16(0x4f01, rd16(uint16_t(s + 0x09)));
		ram_[0x4f03 - 0x4000] = rd(uint16_t(s + 0x0b));
		wr16(0x4efa, rd16(uint16_t(s + 0x1e)));
		ram_[0x508f - 0x4000] = 1;   // Edit mode
		zp_[0xbd] = uint8_t(f);
		zp_[0xbe] = 0;               // output on ($B41D)
		panel_ = Panel();
		nbytes_ = 0;
		for (auto &m : marks_) m = Mark();
		// call $A7B6 with a return to kSentinel
		cpu_.sp = 0x00ff;
		cpu_.cc = 0xD0;
		cpu_.pc = 0xa7b6;
		push16(kSentinel);
		int cur = -1;
		for (long i = 0; i < kMaxSteps; i++) {
			const uint16_t pc = cpu_.pc;
			if (pc == kSentinel) return true;
			if (pc == 0xb41d) { put(cpu_.a); rts(); continue; }   // the byte sender, past its filter
			if (pc == 0xcbbd) { rts(); continue; }                // value -> ESP
			if (pc == 0x8117 || pc == 0x80ff) { rts(); continue; } // kernel waits
			if (pc == 0xa845) {                                   // a field: B = its place on the page
				cur = cpu_.b;
				if (cur >= 0 && cur < 7) marks_[cur].seen = true, marks_[cur].name_from = nbytes_;
			} else if (pc == 0xa852 && cur >= 0 && cur < 7) {
				marks_[cur].name_to = nbytes_;
			} else if (pc == 0xa870 && cur >= 0 && cur < 7) {
				marks_[cur].value_from = nbytes_;
			} else if ((pc == 0xa823 || pc == 0xa800) && cur >= 0 && cur < 7) {
				marks_[cur].value_to = nbytes_;
			}
			if (pc == 0xfffa || cpu_.stopped) return false;
			cpu_.step();
			if (cpu_.pc == rd16(0xfffa)) return false;   // SWI: the OS's own error trap
		}
		return false;
	}
	// the record of field f of unit u if it is a meter (is_meter), else 0
	uint16_t meter_record(int u, int f) const {
		const Unit un = unit(u);
		if (!un.ok || f < 1 || f > un.last) return 0;
		const uint16_t rec = rd16(uint16_t(rd16(uint16_t(ustruct(u) + 0x09)) + 2 * f));
		return rec >= 0x8000 && (rd(uint16_t(rec + 1)) & 0xbf) == 0x09 && rd16(uint16_t(rec + 2)) == kMeterRoutine ? rec : 0;
	}
	// Run the OS from pc until it reaches `stop`, its output going to the panel as in draw(). False if it did not.
	bool call(uint16_t pc, uint16_t stop) {
		cpu_.pc = pc;
		for (long i = 0; i < kMaxSteps; i++) {
			const uint16_t p = cpu_.pc;
			if (p == stop) return true;
			if (p == 0xb41d) { put(cpu_.a); rts(); continue; }
			if (p == 0xcbbd || p == 0x8117 || p == 0x80ff) { rts(); continue; }
			if (p == 0xfffa || cpu_.stopped) return false;
			cpu_.step();
			if (cpu_.pc == rd16(0xfffa)) return false;
		}
		return false;
	}
	void push16(uint16_t v) { wr(cpu_.sp, uint8_t(v)); cpu_.sp--; wr(cpu_.sp, uint8_t(v >> 8)); cpu_.sp--; }
	void rts() { cpu_.pc = uint16_t(rd(uint16_t(cpu_.sp + 1)) << 8 | rd(uint16_t(cpu_.sp + 2))); cpu_.sp = uint16_t(cpu_.sp + 2); }
	void wr16(uint16_t a, uint16_t v) { wr(a, uint8_t(v >> 8)); wr(uint16_t(a + 1), uint8_t(v)); }

	// the characters of bytes [from, to) laid out where the LCD puts them, read in display order, spaces collapsed
	void copy_text(int from, int to, char *out) const {
		char canvas[32];
		bool used[32] = {};
		for (int i = 0; i < 32; i++) canvas[i] = ' ';
		// replay the stream to know each byte's cursor position
		Panel p;
		int need = 0;
		for (int i = 0; i < nbytes_ && i < to; i++) {
			const int at = p.cursor;
			const uint8_t b = bytes_[i];
			const bool printable = need == 0 && b < 0x80;
			if (need > 0) need--;
			else if (b == 0x93) need = 9;
			else if (b == 0x85 || b == 0x86 || b == 0x87 || b == 0x88 || b == 0x89 || b == 0x8d || b == 0x8e || b == 0x8f) need = 1;
			p.rx(b);
			if (i >= from && printable && at >= 0 && at < 32) { canvas[at] = p.lcd[at]; used[at] = true; }
		}
		int n = 0;
		bool space = false;
		for (int i = 0; i < 32 && n < 32; i++) {
			if (!used[i]) { if (n) space = true; continue; }
			char c = canvas[i];
			if (i == 16 && n) space = true;
			if (c == ' ') { if (n) space = true; continue; }
			if (space && n < 31) out[n++] = ' ';
			space = false;
			out[n++] = c;
		}
		out[n] = 0;
	}
	// Who printed each LCD cell: the field (its place on the page, -1 none) and whether as its name or value.
	struct Cell { char c = ' '; int owner = -1; bool value = false; };
	void layout(Cell cells[32]) const {
		for (int i = 0; i < 32; i++) cells[i] = Cell();
		Panel p;
		int need = 0;
		for (int i = 0; i < nbytes_; i++) {
			const int at = p.cursor;
			const uint8_t b = bytes_[i];
			const bool printable = need == 0 && b < 0x80;
			if (need > 0) need--;
			else if (b == 0x93) need = 9;
			else if (b == 0x85 || b == 0x86 || b == 0x87 || b == 0x88 || b == 0x89 || b == 0x8d || b == 0x8e || b == 0x8f) need = 1;
			p.rx(b);
			if (!printable || at < 0 || at >= 32) continue;
			Cell c;
			c.c = p.lcd[at];
			for (int k = 0; k < 7; k++) {
				const Mark &m = marks_[k];
				if (!m.seen) continue;
				if (i >= m.name_from && i < m.name_to) c.owner = k, c.value = false;
				else if (i >= m.value_from && i < m.value_to) c.owner = k, c.value = true;
			}
			cells[at] = c;
		}
	}
	// The field at place k as the page shows it. The OS composes a page from its fields' name strings, so a
	// name can carry the unit of the value before it: "Ref1 Time=   4ms|Level=00 Send=47" is three fields,
	// and "ms" is printed with the second field's name. So, in display order:
	//   - the field's own characters (name and value);
	//   - every line no field's value is on (a title over the page's fields: "Room" over "Decay=0.75 sec",
	//     "Room Detune" over "Rate=18 Depth=06");
	//   - and the unit: characters another field's name prints right after a value, with no space ("Hz",
	//     "ms", "dB" in "Gain=+01dB  Q=08"), go with that value rather than with their own field.
	// the cells' roles: unit_of[i] = the field whose value cell i is the unit of (-1 none); returns the lines
	// (bit 0 the top) that some field's value is on
	int roles(const Cell cells[32], int unit_of[32]) const {
		int vlines[7] = {}, last[7];   // per field: bit L = some of its value is on line L; its last value cell
		for (int j = 0; j < 7; j++) last[j] = -1;
		for (int i = 0; i < 32; i++)
			if (cells[i].owner >= 0 && cells[i].value && cells[i].c != ' ') vlines[cells[i].owner] |= 1 << (i / 16), last[cells[i].owner] = i;
		for (int i = 0; i < 32; i++) unit_of[i] = -1;
		for (int j = 0; j < 7; j++) {
			if (last[j] < 0) continue;
			const int end = (last[j] / 16 + 1) * 16;
			for (int i = last[j] + 1; i < end; i++) {
				const Cell &c = cells[i];
				if (c.c == ' ' || c.owner < 0 || c.owner == j || c.value) break;
				unit_of[i] = j;
			}
			// or a unit after one space, at the front of another field's name ("Slapback   0 ms Level=00")
			int i = last[j] + 1;
			if (i + 1 < end && unit_of[i] < 0 && cells[i].c == ' ' && cells[i + 1].c != ' ') {
				const int from = i + 1, owner = cells[from].owner;
				int to = from;
				while (to < end && cells[to].c != ' ' && cells[to].owner == owner && !cells[to].value) to++;
				char word[8] = {};
				for (int k = from; k < to && k - from < 7; k++) word[k - from] = cells[k].c;
				static const char *const kUnits[] = {"ms", "s", "sec", "us", "Hz", "KHz", "kHz", "dB", "db", "%", "bpm"};
				bool unit = owner >= 0 && owner != j && to - from < 7 && (to == end || cells[to].c == ' ');
				if (unit) {
					unit = false;
					for (const char *u : kUnits) unit = unit || !std::strcmp(word, u);
				}
				if (unit)
					for (int k = from; k < to; k++) unit_of[k] = j;
			}
		}
		return vlines[0] | vlines[1] | vlines[2] | vlines[3] | vlines[4] | vlines[5] | vlines[6];
	}
	// the cells marked in take[], in display order, runs of spaces as one
	static void gather(const Cell cells[32], const bool take[32], char *out, int most) {
		int n = 0;
		bool space = false;
		for (int i = 0; i < 32 && n < most; i++) {
			if (!take[i]) { if (n) space = true; continue; }
			const char c = cells[i].c;
			if (i == 16 && n) space = true;
			if (c == ' ') { if (n) space = true; continue; }
			if (space && n < most - 1) out[n++] = ' ';
			space = false;
			out[n++] = c;
		}
		out[n] = 0;
	}
	void shown_text(int k, char *out) const {
		Cell cells[32];
		layout(cells);
		int unit_of[32];
		const int any = roles(cells, unit_of);
		bool take[32] = {};
		for (int i = 0; i < 32; i++)
			take[i] = !(any >> (i / 16) & 1) || (cells[i].owner == k && unit_of[i] < 0) || unit_of[i] == k;
		gather(cells, take, out, 46);
	}
	// The field at place k in parts:
	//   own      its own name: its name string's characters on the lines values are on, less the unit of the
	//            value before it and its own unit, and a trailing '=' or ':';
	//   reading  its value (less the '=' the printer puts first) with its unit: another field's name printed
	//            right after it ("0" + "ms" in "Time=   0msLevel=00"), or what its own name string prints after
	//            it on the same line (" sec" in "Decay=0.70 sec", "%" in "Min=00%");
	//            (and what its name string prints between an '=' and the value: "1:" in "Ratio=1:  1");
	//   title    the page's lines no value is on ("Hall" over "Decay=0.70 sec").
	// Returns the place of the field whose value this one's goes straight on from, or -1.
	int parts(int k, char *own, char *reading, char *title) const {
		Cell cells[32];
		layout(cells);
		int unit_of[32];
		const int any = roles(cells, unit_of);
		int first = -1, last = -1;
		for (int i = 0; i < 32; i++)
			if (cells[i].owner == k && cells[i].value) {
				if (first < 0) first = i;
				if (cells[i].c != ' ') last = i;
			}
		bool suffix[32] = {};   // its own name's characters after its value, on that line, up to another field's
		if (last >= 0)
			for (int i = last + 1; i < (last / 16 + 1) * 16 && (cells[i].owner < 0 || cells[i].owner == k); i++)
				suffix[i] = cells[i].owner == k && !cells[i].value;
		bool prefix[32] = {};   // its own name's characters between an '=' and its value
		if (first > 0) {
			int i = first - 1;
			while (i >= (first / 16) * 16 && cells[i].owner == k && !cells[i].value && cells[i].c != ' ' && cells[i].c != '=') i--;
			if (i >= 0 && i < first - 1 && cells[i].owner == k && !cells[i].value && cells[i].c == '=')
				for (int j = i + 1; j < first; j++) prefix[j] = true;
		}
		bool take[32];
		for (int i = 0; i < 32; i++)
			take[i] = (any >> (i / 16) & 1) && cells[i].owner == k && !cells[i].value && unit_of[i] < 0 && !suffix[i] && !prefix[i];
		gather(cells, take, own, 32);
		for (int n = int(std::strlen(own)); n > 0 && (own[n - 1] == '=' || own[n - 1] == ':' || own[n - 1] == ' ');) own[--n] = 0;
		char front[33];
		gather(cells, prefix, front, 32);
		for (int i = 0; i < 32; i++) take[i] = (cells[i].owner == k && cells[i].value) || unit_of[i] == k || suffix[i];
		char val[33];
		gather(cells, take, val, 32);
		int lead = 0;
		while (val[lead] == '=' || val[lead] == ' ') lead++;
		std::snprintf(reading, 33, "%s%s", front, val + lead);
		for (int i = 0; i < 32; i++) take[i] = !(any >> (i / 16) & 1);
		gather(cells, take, title, 32);
		int shown = first;   // its first character on show: does it touch another field's value?
		while (shown >= 0 && shown < 32 && cells[shown].owner == k && cells[shown].value && cells[shown].c == ' ') shown++;
		// (that field's value or what goes with it: the '.' in "   0." + "00", which this field's name prints)
		if (shown <= 0 || shown >= 32 || cells[shown].owner != k) return -1;
		if (unit_of[shown - 1] >= 0 && unit_of[shown - 1] != k) return unit_of[shown - 1];   // its '.' printed by this one
		const Cell &t = cells[shown - 1];
		const bool touches = t.owner >= 0 && t.owner != k && t.c != ' ' &&
		                     (t.value || (shown >= 2 && cells[shown - 2].owner == t.owner && cells[shown - 2].value && cells[shown - 2].c != ' '));
		return touches ? t.owner : -1;
	}
	static constexpr uint16_t kSentinel = 0xfff0;
	static constexpr long kMaxSteps = 200000;
	Bus bus_;
	hd6303::Cpu<Bus> cpu_;
	const uint8_t *os_, *data_;
	uint8_t ram_[kRam] = {};
	uint8_t zp_[0x100] = {};
	uint8_t port1_ = 0, latch_ = 0;
	Panel panel_;
	uint8_t bytes_[512] = {};
	int nbytes_ = 0;
	Mark marks_[7];
};

// Names the OS keeps, for menus [M: found by walking the records in the RAM image and the data ROM; the
// record's first byte is its length, then 16 characters of name]. RAM image as Machine::ram_at gives it.
//   configurations 0-49     RAM $6000 + $A3*c   (copied from data ROM $1A000 at a cold start; rewritable);
//                           50 and 51 (the 4U and 2U preset modes) data ROM $4000 + $A3*(c - 50)
//   1U / 2U / 4U presets    RAM $2000 + $33*n / $29F6 + $57*n / $4000 + $9E*n for 0-49 (the user's);
//                           data ROM $0000 / $09F6 / $2000 + the same sizes * (n - 50) for 50-99
// Characters as the panel shows them (panel.h: glyphs $0D/$0E as '{' / '}'); trailing spaces dropped.
enum class PresetKind { U1, U2, U4 };

inline bool record_name(const uint8_t *rec, int len, char out[17]) {
	out[0] = 0;
	if (rec[0] != len) return false;
	int n = 0;
	for (int i = 1; i <= 16; i++) {
		const uint8_t c = rec[i];
		if (c == 0x0d) out[n++] = '{';
		else if (c == 0x0e) out[n++] = '}';
		else if (c >= 0x20 && c < 0x7f) out[n++] = char(c);
		else { out[0] = 0; return false; }
	}
	while (n > 0 && out[n - 1] == ' ') n--;
	out[n] = 0;
	return true;
}
inline bool config_name(const uint8_t *ram, const uint8_t *data, int c, char out[17]) {
	out[0] = 0;
	if (c >= 50 && c <= 51) return record_name(data + 0x4000 + 0xa3 * (c - 50), 0xa3, out);
	return c >= 0 && c < 50 && record_name(ram + 0x6000 + 0xa3 * c, 0xa3, out);
}
inline bool preset_name(const uint8_t *ram, const uint8_t *data, PresetKind k, int n, char out[17]) {
	out[0] = 0;
	if (n < 0 || n > 99) return false;
	static const int len[3] = {0x33, 0x57, 0x9e}, user[3] = {0x2000, 0x29f6, 0x4000}, rom[3] = {0x0000, 0x09f6, 0x2000};
	const int i = int(k);
	return n < 50 ? record_name(ram + user[i] + len[i] * n, len[i], out) : record_name(data + rom[i] + len[i] * (n - 50), len[i], out);
}

}  // namespace dp4
