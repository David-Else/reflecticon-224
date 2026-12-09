// pagereader.h - a DP/2 unit's edit entries as the 1.02 OS shows them, from the OS's own code, without touching
// the running machine. The DP/4's PageReader (dp4/core/pagereader.h) is the model; the addresses here are the
// DP/2 1.02 OS's [V: private project round 8].
//
// The OS draws an edit page with $A441 (the page routine's body; $93CA sets up the context and jumps there):
// it walks back to the page's first entry, then per entry calls $A4DE, which prints the entry's name (the
// string its record points at, printed from code bank 7 by $AFE6), sends <88 k> <88 07> <89 07>, and prints
// the value with one printer per record type. Stepping the real panel through every entry takes the OS
// 60-100 ms an entry (the panel link sends one byte a timer tick) and lights keys on the panel. Instead,
// PageReader runs $A441 on a side 6303 (hd6303 bare mode: no interrupts) over a copy of the machine's 32 KB
// battery RAM, with the OS EPROM and the code EPROM's 8 KB banks mapped as on the board:
//   - the byte sender ($B065) is cut at $B07B, after its filter and before the ring and the wait after $8C;
//     each byte goes to a small LCD model (Lcd below: the text commands of panel.h) instead;
//   - per entry, the bytes of its name and of its value are told apart by where the CPU is: the name is what
//     $AFE6 prints when $A505 calls it, the value what follows <89 07> ($A531) until $A4DE returns.
// A page costs a few thousand instructions (all 1735 entries of the 83 algorithms: about 30 ms).
//
// The context comes from the unit's struct ($51C6 + u*$3E [V]: u = 0 A, 1 B, 2 the configuration): +$06 the
// algorithm, +$07 its descriptor, +$09 the entry list (pointers to records in the OS EPROM), +$0B the last
// entry number, +$11 the entry last shown, +$20 the value block ($22 bytes, in RAM page 0). Records [V $A4DE,
// $8B3D]: byte 0 bit 6 = on the page of the entry before, bit 7 = more entries on this page; byte 1 = type
// (bit 6 = read only; $49 = GainChange, a meter); bytes 2-3 = min, max or a table pointer; bytes 4-5 = the
// value's offset in the block; bytes 6-7 = the name string. Algorithms [V $8BA1]: 0-$52, descriptor =
// word at $CBB5 + 2*alg; descriptor +4 = the entry list, +6 = the last entry number. A 2U preset's record
// holds the two units' blocks as a load copies them: its name after the length byte, then A's block and B's
// ($22 bytes each, byte 0 the algorithm) [M: private project round 8, all bytes alike after a load].
//
// GainChange (records $E122 and $E12D, type $49) is a meter: its record's bytes 2-3 are its printer ($A266),
// bytes 4-5 a table of the dB texts, bytes 9-10 one of the bar on line 2. The printer clears $5E94 (the meter's
// value) and the peak it holds ($5F51, over 8 updates counted in $5F50), then, in edit mode on that page,
// draws $5E94 as a bar and the peak as dB. While the page is up the OS fills $5E94 every fourth pass of $C84A:
// it reads GPR $BF of the unit's ESP through $C30B (24 bits, high byte first into $E3-$E5) and looks the top
// bits up in a table in code bank $0A, then calls the printer again past its clears ($A26F) [V: private
// project round 11, from the 1.02 code and a traced page draw]. A copy of the battery RAM never has the value,
// so set_meter() gives the drawing one: meter_index() maps a GPR value as $C84A does, and the drawing puts it
// in $5E94 after the printer's clears, so the page draws it as the unit's display would.
//
// What a page shows is split per entry (layout(), parts()): the heading over it, its own name, and its value
// with the unit the page prints after it. The OS composes a page from its entries' name strings, so a name
// string can carry a title ("Hall" over "Decay=2.15 sec"), text after the value (" sec") or the unit of the
// entry before ("ms Level" after "Time=  55").
//
// Allocation-free after construction; not thread-safe (one owner).
#pragma once
#include "../../ensoniq/cpu6303/hd6303.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace dp2 {

class PageReader {
public:
    static constexpr int kRam = 0x8000;
    static constexpr int kAlgorithms = 0x53;
    static constexpr int kBlock = 0x22;   // a unit's value block

    struct Field {
        bool ok = false;
        int number = 0;            // the entry number (0 = the algorithm)
        int type = 0;              // record byte 1 without the read-only bit
        bool read_only = false;    // bit 6 of the type (GainChange, $49: a meter)
        uint16_t record = 0;       // the record's address in the OS EPROM
        int page_first = 0;        // the first entry on its page
        int on_page = 0;           // its place on the page (0-6)
        int of = 0;                // the entries on the page
        char name[33] = {};        // all the text its name string prints, in display order, spaces collapsed
        char heading[33] = {};     // the page's heading over it: the text of lines with no value on them ("Hall
                                   // Detune"), or, for an entry on line 2 under a line-1 entry, that entry's
                                   // name but its last word ("Ref1" over "Level"); "" none
        char own[33] = {};         // its own name on its value's line ("Decay", "Rate", "Hall Diffusn1"), "" none
        char value[33] = {};       // its value as printed, with the unit after it ("2.15 sec", "55ms", "Off"); for
                                   // values printed as one ("0.00 ms"), all of it
        bool joined = false;       // its value is printed as the fine part of the entry before's ("0.00": .00)
        char lcd[33] = {};         // the whole page as the LCD shows it
    };

    struct Unit {
        bool ok = false;
        int algorithm = -1;
        int last = -1;             // the last entry number
        uint16_t list = 0, block = 0;
    };

    PageReader(const uint8_t* os32k, const uint8_t* code256k) : bus_{this}, cpu_(bus_, hd6303::Variant::HD6303), os_(os32k), code_(code256k) {
        cpu_.bare = true;
    }

    // Take a battery RAM image (32 KB, as Engine::battery() gives it) for the following calls.
    void load(const uint8_t* ram) {
        std::memcpy(ram_, ram, kRam);
        drawn_u_ = -1;
    }

    static uint16_t ustruct(int u) { return uint16_t(0x51c6 + u * 0x3e); }

    Unit unit(int u) const {
        Unit r;
        if (u < 0 || u > 2) return r;
        const uint16_t s = ustruct(u);
        r.algorithm = rd(uint16_t(s + 0x06));
        r.last = rd(uint16_t(s + 0x0b));
        r.list = rd16(uint16_t(s + 0x09));
        r.block = rd16(uint16_t(s + 0x20));
        r.ok = r.list >= 0x8000 && r.last < 64 && r.block >= 0x4000 && r.block <= 0x8000 - kBlock;
        return r;
    }

    // The entry list and last entry number of algorithm `alg`, from the OS's table; false if there is none.
    bool algorithm(int alg, uint16_t* list, int* last) const {
        if (alg < 0 || alg >= kAlgorithms) return false;
        const uint16_t d = rd16(uint16_t(0xcbb5 + 2 * alg));
        if (d < 0x8000) return false;
        *list = rd16(uint16_t(d + 4));
        *last = rd(uint16_t(d + 6));
        return *list >= 0x8000 && *last < 64;
    }

    // Put a value block (kBlock bytes, byte 0 the algorithm: a 2U preset's, as a load would copy it) in unit
    // u (0 A, 1 B) of the copy, with its algorithm's entries. False if the OS has no such algorithm.
    bool use_block(int u, const uint8_t* block) {
        uint16_t list;
        int last;
        if (u < 0 || u > 1 || !algorithm(block[0], &list, &last)) return false;
        const uint16_t s = ustruct(u);
        const uint16_t at = rd16(uint16_t(s + 0x20));
        if (at < 0x4000 || at > 0x8000 - kBlock) return false;
        wr(uint16_t(s + 0x06), block[0]);
        wr16(uint16_t(s + 0x07), rd16(uint16_t(0xcbb5 + 2 * block[0])));
        wr16(uint16_t(s + 0x09), list);
        wr(uint16_t(s + 0x0b), uint8_t(last));
        for (int i = 0; i < kBlock; i++) wr(uint16_t(at + i), block[i]);
        drawn_u_ = -1;
        return true;
    }
    // The values the OS takes for an entry (its SysEx parameter change), by its record's type byte: the checks
    // in code bank $17 at $2A54, one per type, against the value's low byte for 8-bit types (signed for 1 and
    // 3) and against both bytes for 6 and $12. Types 5, 9, B, C, those with bit 6 set and those from $16 up
    // are refused whatever the value [V: private project round 6]. False: the OS takes no value for it.
    bool range(uint16_t rec, int32_t& lo, int32_t& hi, bool& wide, bool& sign) const {
        const uint8_t t = rd(uint16_t(rec + 1));
        lo = hi = 0, wide = sign = false;
        if ((t & 0x40) || t >= 0x16) return false;
        switch (t) {
            case 0x00: case 0x02: case 0x07: case 0x0a: case 0x0e: case 0x10: case 0x13: case 0x14:
                hi = rd(uint16_t(rec + 3));
                break;
            case 0x01: case 0x03:
                lo = int8_t(rd(uint16_t(rec + 2))), hi = int8_t(rd(uint16_t(rec + 3))), sign = true;
                break;
            case 0x04: case 0x11: case 0x15:
                hi = rd(uint16_t(rd16(uint16_t(rec + 2)) + 3));
                break;
            case 0x06:
                hi = rd16(uint16_t(rec + 2)), wide = true;
                break;
            case 0x12: {
                const uint16_t q = rd16(uint16_t(rec + 2));
                lo = rd16(uint16_t(q + 1)), hi = rd16(uint16_t(q + 3)), wide = true;
                break;
            }
            case 0x08: hi = 1; break;
            case 0x0d: hi = 0x8d; break;
            case 0x0f: hi = 0xcb; break;
            default: return false;
        }
        return hi > lo;
    }
    // Algorithm `alg` in unit u with every value at the least the OS takes (or the most, `most`): for a
    // catalog, as the names do not depend on the values.
    bool use_algorithm(int u, int alg, bool most = false) {
        uint16_t list;
        int last;
        if (!algorithm(alg, &list, &last)) return false;
        uint8_t b[kBlock] = {uint8_t(alg)};
        for (int e = 1; e <= last; e++) {
            const uint16_t rec = rd16(uint16_t(list + 2 * e));
            int32_t lo, hi;
            bool wide, sign;
            if (rec < 0x8000 || !range(rec, lo, hi, wide, sign)) continue;
            const uint16_t off = rd16(uint16_t(rec + 4));
            const int32_t v = most ? hi : lo;
            if (off == 0 || off + (wide ? 1 : 0) >= kBlock) continue;
            if (wide) b[off] = uint8_t(v >> 8), b[off + 1] = uint8_t(v);
            else b[off] = uint8_t(v);
        }
        return use_block(u, b);
    }

    // Entry e of unit u at value v (as the OS keeps it: a type 1 or 3 value as its signed byte), for a page's
    // text at that value. False if the OS takes no value for it.
    bool use_value(int u, int e, int32_t v) {
        const Unit un = unit(u);
        if (!un.ok || e < 1 || e > un.last) return false;
        const uint16_t rec = rd16(uint16_t(un.list + 2 * e));
        int32_t lo, hi;
        bool wide, sign;
        if (rec < 0x8000 || !range(rec, lo, hi, wide, sign) || v < lo || v > hi) return false;
        const uint16_t off = rd16(uint16_t(rec + 4));
        if (off == 0 || off + (wide ? 1 : 0) >= kBlock) return false;
        if (wide) wr16(uint16_t(un.block + off), uint16_t(v));
        else wr(uint16_t(un.block + off), uint8_t(v));
        drawn_u_ = -1;
        return true;
    }

    // Entry e's record in unit u's list, or 0.
    uint16_t record(int u, int e) const {
        const Unit un = unit(u);
        if (!un.ok || e < 0 || e > un.last) return 0;
        const uint16_t rec = rd16(uint16_t(un.list + 2 * e));
        return rec >= 0x8000 ? rec : 0;
    }
    // The GainChange meter's value ($5E94) for a reading of GPR $BF (its top 16 bits, `hi16`), as $C84A makes
    // it: record $E122 looks the top byte up at $2F03 in code bank $0A; the other meter halves it when it is 4
    // or more (signed) and looks it up at $2F83, else looks the top 12 bits up at $2FC3. -1 for no meter record.
    int meter_index(uint16_t rec, uint16_t hi16) const {
        if (rec != 0xe122 && rec != 0xe12d) return -1;
        const uint8_t b = uint8_t(hi16 >> 8);
        const uint16_t at = rec == 0xe122 ? uint16_t(0x2f03 + b) : int8_t(b) >= 4 ? uint16_t(0x2f83 + (b >> 1)) : uint16_t(0x2fc3 + (hi16 >> 4));
        return code_[0x0a * 0x2000 + (at - 0x2000)];
    }
    // The meter value the next drawing of a GainChange page shows (meter_index()); -1 the OS's own drawing (0).
    void set_meter(int v) {
        meter_ = v;
        drawn_u_ = -1;
    }

    // Entry e of unit u: its record and the OS's drawing of its page, split into its parts.
    bool field(int u, int e, Field* out) {
        *out = Field();
        const Unit un = unit(u);
        if (!un.ok || e < 0 || e > un.last) return false;
        const uint16_t rec = rd16(uint16_t(un.list + 2 * e));
        if (rec < 0x8000) return false;
        Field& o = *out;
        o.number = e;
        o.record = rec;
        const uint8_t t = rd(uint16_t(rec + 1));
        o.type = t & 0xbf;
        o.read_only = (t & 0x40) != 0;
        int first = e, end = e;
        while (first > 0 && (rd(rd16(uint16_t(un.list + 2 * first))) & 0x40)) first--;
        while (end < un.last && (rd(rd16(uint16_t(un.list + 2 * (end + 1)))) & 0x40)) end++;
        o.page_first = first;
        o.on_page = e - first;
        o.of = end - first + 1;
        if (o.on_page > 6) return false;
        if (drawn_u_ != u || drawn_first_ != first) {   // a page drawn once serves each entry on it
            drawn_u_ = -1;
            if (!draw(u, e)) return false;
            layout(cells_);
            drawn_u_ = u, drawn_first_ = first;
        }
        if (!marks_[o.on_page].seen) return false;
        parts(o.on_page, &o);
        std::memcpy(o.lcd, lcd_.lcd, 32);
        o.lcd[32] = 0;
        o.ok = true;
        return true;
    }

#ifdef PAGEREADER_DEBUG
    // after field(): each LCD cell's owner (digit = name, letter = value, '.' none)
    void debug_owners(char out[33]) const {
        for (int i = 0; i < 32; i++) out[i] = cells_[i].owner < 0 ? '.' : char((cells_[i].value ? 'a' : '0') + cells_[i].owner);
        out[32] = 0;
    }
#endif

private:
    struct Bus {
        PageReader* r;
        uint8_t read(uint16_t a) { return r->rd(a); }
        void write(uint16_t a, uint8_t v) { r->wr(a, v); }
        uint8_t port_in(int) { return 0xff; }
        void port_out(int, uint8_t, uint8_t) {}
        void sci_tx(uint8_t) {}
        bool irq1() { return false; }
    };
    struct Mark { bool seen = false; int name_from = 0, name_to = 0, value_from = 0, value_to = 0; };
    // the text side of the panel (panel.h): characters, $87 n cursor, $88 n / $89 n save and restore it, $8C
    // clear, $85 $10/$14 cursor left/right; the other commands' arguments are skipped
    struct Lcd {
        char lcd[32];
        int cursor = 0, slot[8] = {}, need = 0;
        uint8_t cmd = 0;
        Lcd() { clear(); }
        void clear() { for (char& c : lcd) c = ' '; cursor = 0; }
        static int args(uint8_t b) {
            if (b == 0x93) return 9;
            return b == 0x85 || b == 0x86 || b == 0x87 || b == 0x88 || b == 0x89 || b == 0x8d || b == 0x8e || b == 0x8f;
        }
        bool printable() const { return need == 0; }
        void rx(uint8_t b) {
            if (need > 0) {
                if (need-- == args(cmd)) {   // the first argument
                    if (cmd == 0x87) cursor = b & 31;
                    else if (cmd == 0x88) slot[b & 7] = cursor;
                    else if (cmd == 0x89) cursor = slot[b & 7];
                    else if (cmd == 0x85 && b == 0x10) cursor = (cursor + 31) & 31;
                    else if (cmd == 0x85 && b == 0x14) cursor = (cursor + 1) & 31;
                }
                return;
            }
            if (b < 0x80) { lcd[cursor] = b >= 0x20 && b < 0x7f ? char(b) : '~'; cursor = (cursor + 1) & 31; return; }
            cmd = b;
            need = args(b);
            if (b == 0x8c) clear();
        }
    };
    // Who printed each LCD cell: the entry (its place on the page, -1 none) and whether as its name or value.
    struct Cell { char c = ' '; int owner = -1; bool value = false; int unit_of = -1; };

    // the board's map (core/dp2.hpp): RAM page 0 at $4000, the page bits 7-6 of $1000 select at $6000, the
    // code EPROM's bank (bits 4-0) at $2000
    uint8_t rd(uint16_t a) const {
        if (a >= 0x8000) return os_[a - 0x8000];
        if (a >= 0x6000) return ram_[((latch_ >> 6) & 3) * 0x2000 + (a - 0x6000)];
        if (a >= 0x4000) return ram_[a - 0x4000];
        if (a >= 0x2000) return code_[(latch_ & 0x1f) * 0x2000 + (a - 0x2000)];
        if (a < 0x100) return zp_[a];
        if (a == 0x1800) return 0x02;   // ACIA: transmitter empty
        return 0xff;
    }
    uint16_t rd16(uint16_t a) const { return uint16_t(rd(a) << 8 | rd(uint16_t(a + 1))); }
    void wr(uint16_t a, uint8_t v) {
        if (a >= 0x8000 || (a >= 0x2000 && a < 0x4000)) return;
        if (a >= 0x6000) { ram_[((latch_ >> 6) & 3) * 0x2000 + (a - 0x6000)] = v; return; }
        if (a >= 0x4000) { ram_[a - 0x4000] = v; return; }
        if (a < 0x100) { zp_[a] = v; return; }
        if (a == 0x1000) { latch_ = v; return; }
        if (a == 0x1801) { put(v); return; }   // a byte sent directly
    }
    void wr16(uint16_t a, uint16_t v) { wr(a, uint8_t(v >> 8)); wr(uint16_t(a + 1), uint8_t(v)); }

    void put(uint8_t b) {
        if (nbytes_ < int(sizeof bytes_)) bytes_[nbytes_++] = b;
        lcd_.rx(b);
    }

    // Run the page routine for entry e of unit u. False if it did not come back.
    bool draw(int u, int e) {
        const uint16_t s = ustruct(u);
        // the context $93CA sets up for the selected unit, with the entry to draw in $BE
        std::memset(zp_, 0, sizeof zp_);
        latch_ = 0xc0, zp_[0x92] = 0xc0;
        wr(0x5d76, uint8_t(u));
        wr16(0x5d81, uint16_t(s + 0x11));
        zp_[0xbe] = uint8_t(e);
        wr(0x5d80, rd(uint16_t(s + 0x0b)));
        wr16(0x5d7e, rd16(uint16_t(s + 0x09)));
        wr16(0x5d77, rd16(uint16_t(s + 0x20)));
        wr(0x5f43, 1);       // edit mode
        wr(0x5ef4, 0);       // output on ($B07B)
        lcd_ = Lcd();
        nbytes_ = 0;
        for (auto& m : marks_) m = Mark();
        cpu_.sp = 0x00ff;
        cpu_.cc = 0xd0;
        cpu_.pc = 0xa441;
        push16(kSentinel);
        int cur = -1;
        bool in_value = false;
        for (long i = 0; i < kMaxSteps; i++) {
            const uint16_t pc = cpu_.pc;
            if (pc == kSentinel) return true;
            if (pc == 0xb07b) { put(cpu_.a); rts(); continue; }   // the byte sender, past its filter
            if (pc == 0x8124 || pc == 0x810c) { rts(); continue; } // kernel waits
            if (pc == 0xa26f && meter_ >= 0) wr(0x5e94, uint8_t(meter_));   // the meter printer, past its clears
            if (pc == 0xa4de) {                                   // an entry: $5D8A = its place on the page
                cur = rd(0x5d8a);
                in_value = false;
                if (cur >= 0 && cur < 7) marks_[cur] = Mark(), marks_[cur].seen = true;
            } else if (cur >= 0 && cur < 7) {
                Mark& m = marks_[cur];
                if (pc == 0xa505) m.name_from = nbytes_;
                else if (pc == 0xa508) m.name_to = nbytes_;
                else if (pc == 0xa531) m.value_from = nbytes_, in_value = true;
                else if ((pc == 0xa498 || pc == 0xa4c4) && in_value) m.value_to = nbytes_, in_value = false;   // $A4DE returned
            }
            if (cpu_.stopped) return false;
            cpu_.step();
            if (cpu_.pc == rd16(0xfffa)) return false;   // SWI: the OS's own error trap
        }
        return false;
    }
    void push16(uint16_t v) { wr(cpu_.sp, uint8_t(v)); cpu_.sp--; wr(cpu_.sp, uint8_t(v >> 8)); cpu_.sp--; }
    void rts() { cpu_.pc = uint16_t(rd(uint16_t(cpu_.sp + 1)) << 8 | rd(uint16_t(cpu_.sp + 2))); cpu_.sp = uint16_t(cpu_.sp + 2); }

    void layout(Cell cells[32]) {
        for (int i = 0; i < 32; i++) cells[i] = Cell();
        Lcd p;
        for (int i = 0; i < nbytes_; i++) {
            const int at = p.cursor;
            const uint8_t b = bytes_[i];
            const bool printable = p.printable() && b < 0x80;
            p.rx(b);
            if (!printable) continue;
            Cell c;
            c.c = p.lcd[at];
            for (int k = 0; k < 7; k++) {
                const Mark& m = marks_[k];
                if (!m.seen) continue;
                if (i >= m.name_from && i < m.name_to) c.owner = k, c.value = false;
                else if (i >= m.value_from && i < m.value_to) c.owner = k, c.value = true;
            }
            cells[at] = c;
        }
        // values printed as one number: an entry whose name is no more than punctuation between its value and
        // the one before ("Time=   0.00 ms": whole milliseconds, its name ".", then hundredths)
        group_[0] = 0;
        for (int k = 1; k < 7; k++) {
            group_[k] = k;
            const int f = first_value(cells, k), l = last_value(cells, k - 1);
            if (f < 0 || l < 0 || f <= l || f / 16 != l / 16) continue;
            bool joined = true;
            for (int i = 0; i < 32; i++) {
                const Cell& x = cells[i];
                if (x.owner != k || x.value || x.c == ' ') continue;
                joined = joined && i > l && i < f && !((x.c >= '0' && x.c <= '9') || (x.c >= 'A' && x.c <= 'Z') || (x.c >= 'a' && x.c <= 'z'));
            }
            for (int i = l + 1; i < f; i++) joined = joined && cells[i].owner == k && !cells[i].value;
            if (joined) group_[k] = group_[k - 1];
        }
        // the unit after each value (or values printed as one): its own name's text after it (" sec", "%"),
        // or another entry's name printed after it, with no space ("ms" in "Time=  55ms|Level=00"), or one
        // space when more of that name follows ("0 ms Level=00")
        for (int k = 0; k < 7; k++) {
            int last = -1;
            for (int j = 0; j < 7; j++)
                if (group_[j] == k) last = std::max(last, last_value(cells, j));
            if (last < 0 || group_[k] != k) continue;
            const int end = (last / 16 + 1) * 16;
            int j = last + 1, spaces = 0;
            while (j < end && cells[j].c == ' ') j++, spaces++;
            if (j >= end || cells[j].value || cells[j].owner < 0) continue;
            const int o = cells[j].owner;
            if (group_[o] == k) {
                for (int i = last + 1; i < end && (cells[i].c == ' ' || (group_[cells[i].owner < 0 ? 0 : cells[i].owner] == k && cells[i].owner >= 0 && !cells[i].value)); i++)
                    cells[i].unit_of = k;
                continue;
            }
            int w = j;
            while (w < end && cells[w].c != ' ' && cells[w].owner == o && !cells[w].value) w++;
            bool more = false;   // more of o's name before o's value
            const int fo = first_value(cells, o);
            for (int i = w; i < 32 && (fo < 0 || i < fo); i++) more = more || (cells[i].owner == o && !cells[i].value && cells[i].c != ' ');
            if (spaces == 0 || (spaces == 1 && more))
                for (int i = j; i < w; i++) cells[i].unit_of = k;
        }
        for (int i = 0; i < 32; i++)   // a joined value's unit is each member's
            if (cells[i].unit_of >= 0) cells[i].unit_of = group_[cells[i].unit_of];
    }
    static int last_value(const Cell cells[32], int k) {
        int last = -1;
        for (int i = 0; i < 32; i++)
            if (cells[i].owner == k && cells[i].value && cells[i].c != ' ') last = i;
        return last;
    }
    static int first_value(const Cell cells[32], int k) {
        for (int i = 0; i < 32; i++)
            if (cells[i].owner == k && cells[i].value && cells[i].c != ' ') return i;
        return -1;
    }
    // the characters of the cells `take` picks, in display order, each run of spaces (and the line break) one
    // space, trimmed
    template <class F>
    static void text(const Cell cells[32], F take, char* out, int cap = 33) {
        int n = 0;
        bool space = false;
        for (int i = 0; i < 32 && n < cap - 1; i++) {
            if (!take(i)) { if (n) space = true; continue; }
            const char c = cells[i].c;
            if (i == 16 && n) space = true;
            if (c == ' ') { if (n) space = true; continue; }
            if (space && n < cap - 2) out[n++] = ' ';
            space = false;
            out[n++] = c;
        }
        out[n] = 0;
    }

    void parts(int k, Field* o) const {
        const Cell* c = cells_;
        const int g = group_[k];
        int vlines = 0;   // bit L: some entry's value is on line L
        for (int i = 0; i < 32; i++)
            if (c[i].owner >= 0 && c[i].value && c[i].c != ' ') vlines |= 1 << (i / 16);
        text(c, [&](int i) { return c[i].owner == k && !c[i].value; }, o->name);
        // its own name: the names' text right before its value on that line (whoever's string printed it:
        // "Trigger Mask" before "=Off" is printed with the entry after it), back to the last value or unit
        const int f = first_value(c, k);
        bool mine[32] = {};
        if (f >= 0 && g == k) {
            for (int i = f - 1; i >= (f / 16) * 16; i--) {
                if (c[i].owner == k && c[i].value) continue;   // its value's leading spaces
                if (c[i].value || c[i].unit_of >= 0) break;
                if (c[i].owner >= 0) mine[i] = true;
            }
        }
        text(c, [&](int i) { return mine[i]; }, o->own);
        // a name string can print the start of the value: "Exp  Ratio=1:  1" (the value is "  1")
        char pre[17] = {};
        if (char* eq = std::strchr(o->own, '=')) {
            std::snprintf(pre, sizeof pre, "%s", eq + 1);
            *eq = 0;
            for (int n = int(std::strlen(o->own)); n > 0 && o->own[n - 1] == ' '; n--) o->own[n - 1] = 0;
        }
        // its value (all of a joined one) and that value's unit
        int last = -1;
        for (int j = 0; j < 7; j++)
            if (group_[j] == g) last = std::max(last, last_value(c, j));
        const int gf = first_value(c, g);
        char v[33];   // the group's values and the punctuation between them
        text(c, [&](int i) { return c[i].owner >= 0 && group_[c[i].owner] == g && (c[i].value || (i > gf && i < last)); }, v);
        char u[17];
        text(c, [&](int i) { return c[i].unit_of == g; }, u, 17);
        const char* p = v;
        while (*p == '=' || *p == ' ') p++;
        int ufirst = -1;
        for (int i = 31; i >= 0; i--)
            if (c[i].unit_of == g && c[i].c != ' ') ufirst = i;
        const bool gap = ufirst > last + 1;
        std::snprintf(o->value, sizeof o->value, "%s%s%s%s", pre, p, *u && gap ? " " : "", u);
        // the heading: the text of the lines no value is on; else, for an entry on line 2 below a line-1 entry,
        // that entry's own name but its last word, unless the two are a pair named alike ("HighPass Fc" over
        // "LowPass Fc")
        text(c, [&](int i) { return c[i].owner >= 0 && !c[i].value && c[i].unit_of < 0 && !(vlines >> (i / 16) & 1); }, o->heading);
        if (!o->heading[0] && k > 0 && f >= 16 && first_value(c, 0) >= 0 && first_value(c, 0) < 16) {
            Field top;
            parts(0, &top);
            const char* sp = std::strrchr(top.own, ' ');
            const char* me = std::strrchr(o->own, ' ');
            me = me ? me + 1 : o->own;
            if (sp && std::strcmp(sp + 1, me) != 0) {
                const int n = int(sp - top.own);
                std::memcpy(o->heading, top.own, size_t(n));
                o->heading[n] = 0;
            }
        }
        o->joined = g != k;
    }

    static constexpr uint16_t kSentinel = 0xfff0;
    static constexpr long kMaxSteps = 200000;
    Bus bus_;
    hd6303::Cpu<Bus> cpu_;
    const uint8_t *os_, *code_;
    uint8_t ram_[kRam] = {};
    uint8_t zp_[0x100] = {};
    uint8_t latch_ = 0xc0;
    Lcd lcd_;
    uint8_t bytes_[512] = {};
    int nbytes_ = 0;
    Mark marks_[7];
    Cell cells_[32];
    int group_[7] = {};                     // per place on the page: the first entry of the value it is part of
    int drawn_u_ = -1, drawn_first_ = -1;   // the page cells_ holds
    int meter_ = -1;                        // set_meter()
};

}  // namespace dp2
