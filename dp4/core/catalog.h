// catalog.h - every DP/4 algorithm's edit fields, named for a host editor, from the OS's own tables (OS 1.15).
//
// Built once at boot from the user's ROMs (nothing ROM-derived is kept in source): for each of the 62
// algorithms ($CECB descriptors), PageReader points a unit at the algorithm (set_algorithm) and draws every
// field's page as the OS would; the parts of each drawing (the field's own name, its value with its unit,
// the page's title lines) give
//   label   a short row name: the field's name with the page title in front of it when there is one, less the
//           algorithm's own words at the front ("Hall Decay=0.70 sec" -> "Decay", "Hall Predelay Time=" ->
//           "Predelay Time", "PitchShifter Vc1 Semi=" -> "Vc1 Semi"); fields without a name of their own
//           are the title and their place ("Early Ref Levels" -> "Early Ref Levels 1".."4"; "Env Levels
//           (1-5)" -> "Env Levels 1".."5"); a label two fields would share gets the first word of its page
//           ("Level" on the "Ref1 Time=" page -> "Ref1 Level", on "MultiTap 2 Time=" -> "MultiTap 2 Level"). See
//           label rules in name() below.
//   kind    Meter (read only: GainChange); Choice, a list: the drawer prints a word for every value ("Off",
//           "On"; "Internal Clock", "MIDI clocks", "FtSw 1 Tapping"; the mod sources), its texts kept as
//           names; Number, the rest: numbers with or without a unit, also with an "Off" at an end (the mod
//           destinations, "Off", "001".."034"). Found by drawing: one value in the middle first (a number
//           there rules a list out), then every value. 131 lists of 2-9 names; no list's names change with
//           the other fields' values (all 300 presets). The field types do not tell: of the types 4, 8, $11
//           and $14, the $14 mod destinations and type 4's speaker cutoffs ("2.0 KHz") print numbers, and
//           seven type $15 fields print words.
//   min, max, wide   as the OS accepts them (PageReader::Field)
//   modulation   where the two modulation routings start: the first list field named "Mod..." whose names
//           are the controllers ("Off", "Cntrl-1 MIDI Control#004" .. "Cntrl-8 Mod Wheel #001"), "Mod1 Src". In
//           the 55 algorithms that have them they are the last 8 fields (Mod1/Mod2 Src, Destination Parameter,
//           Param Range Min, Max); at most 23 fields come before them.
// 62 algorithms, 1174 fields, 131 lists: about 35 ms.
//
// predict() writes what a load will put in a unit's value area over a RAM copy, from the records [M, checked
// against the OS by pagecheck]: a preset's bytes from 17 on go to the unit's area (the bases are $4849,
// $486B, $488F, $48B1 for units A-D in every configuration), a configuration's bytes 17-162 to all four
// areas from $4849, its byte 158 is the unit arrangement ($4979) and byte 157 the gate array's input select
// ($4978). So a host's program change can be
// named and read at once, before the OS has loaded it.
//
// Allocation-free after construction; not thread-safe (one owner).
#pragma once
#include "pagereader.h"
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace dp4 {

class Catalog {
public:
	static constexpr int kMostFields = 64;
	static constexpr int kMostNames = 64, kNameLen = 32;   // per algorithm (the most is 31), and per name
	enum class Kind : uint8_t { Number, Choice, Meter };
	struct Field {
		bool ok = false;
		uint8_t type = 0;
		Kind kind = Kind::Number;
		bool read_only = false, wide = false;
		int min = 0, max = 0;
		char label[40] = {};
		uint8_t first_name = 0, names = 0;   // a Choice: its names (max - min + 1) in Algorithm::names from first_name
	};
	struct Algorithm {
		bool ok = false;
		char name[17] = {};
		int last = -1;             // the last field number (0 = the algorithm)
		Field field[kMostFields];
		int names_used = 0;
		char names[kMostNames][kNameLen] = {};
		int modulation = 0;   // the first field of the modulation pages ("Mod1 Src"), or 0 where it has none
		// the fields before the modulation pages (all of them where it has none)
		int before_modulation() const { return modulation > 0 ? modulation - 1 : last; }
		// a Choice field's name for value min + k, as the drawer prints it (the field's readout then), or ""
		const char *choice(int f, int k) const {
			const Field &o = field[f];
			return f >= 1 && f <= last && o.kind == Kind::Choice && k >= 0 && k < o.names ? names[o.first_name + k] : "";
		}
	};

	// From a RAM image of the running OS (any configuration: unit A's struct is used for every algorithm).
	// False if no algorithm could be read.
	bool build(PageReader &pr, const uint8_t *ram) {
		int any = 0;
		for (int a = 0; a < PageReader::kAlgorithms; a++) {
			alg_[a] = Algorithm();
			pr.load(ram);
			if (pr.set_algorithm(0, a) && read_unit(pr, 0, &alg_[a])) any++;
		}
		return any > 0;
	}
	const Algorithm *algorithm(int a) const { return a >= 0 && a < PageReader::kAlgorithms && alg_[a].ok ? &alg_[a] : nullptr; }

	// Unit u's fields as pr reads them now, named by the rules below (for the catalog, and to check it against
	// a unit the OS itself has loaded). False if the unit cannot be read.
	bool read_unit(PageReader &pr, int u, Algorithm *out) {
		Algorithm &al = *out;
		al = Algorithm();
		const PageReader::Unit un = pr.unit(u);
		if (!un.ok || un.last >= kMostFields) return false;
		pr.algorithm_name(un.algorithm, al.name);
		al.last = un.last;
		for (int f = 1; f <= un.last; f++) {
			PageReader::Field pf;
			Raw &r = raw_[f];
			r = Raw();
			if (!pr.field(u, f, &pf)) continue;
			Field &o = al.field[f];
			o.ok = true;
			o.type = uint8_t(pf.type);
			o.read_only = pf.read_only;
			o.wide = pf.wide;
			o.min = pf.min, o.max = pf.max;
			o.kind = pf.read_only ? Kind::Meter : Kind::Number;
			r.ok = true;
			r.page = pf.page_first, r.place = pf.on_page, r.follows = pf.follows;
			std::snprintf(r.own, sizeof r.own, "%s", pf.own);
			std::snprintf(r.title, sizeof r.title, "%s", pf.title);
			if (!pf.read_only) list(pr, u, f, pf.value, &al);
		}
		name(al);
		for (int f = 1; f <= al.last && !al.modulation; f++)
			if (!std::strncmp(al.field[f].label, "Mod", 3))
				for (int k = 0; k < al.field[f].names; k++)
					if (!std::strncmp(al.choice(f, k), "Cntrl-", 6)) {
						al.modulation = f;
						break;
					}
		al.ok = true;
		return true;
	}

	// ---- what a load will put in the units' areas (see the top) ----
	static constexpr uint16_t kUnitBase[4] = {0x4849, 0x486B, 0x488F, 0x48B1};
	static constexpr int kConfigLen = 0xa3, kArrangementByte = 158, kSelectByte = 157;
	// Configuration c's record: RAM $6000 + $A3*c for 0-49, data ROM $4000 + $A3*(c - 50) for 50 and 51.
	static const uint8_t *config_record(const uint8_t *ram, const uint8_t *data, int c) {
		const uint8_t *r = c >= 0 && c < 50 ? ram + 0x6000 + kConfigLen * c : c >= 50 && c <= 51 ? data + 0x4000 + kConfigLen * (c - 50) : nullptr;
		return r && r[0] == kConfigLen ? r : nullptr;
	}
	// Preset n's record of kind k (as preset_name() finds it), and its length.
	static const uint8_t *preset_record(const uint8_t *ram, const uint8_t *data, PresetKind k, int n, int *len) {
		static const int lens[3] = {0x33, 0x57, 0x9e}, user[3] = {0x2000, 0x29f6, 0x4000}, rom[3] = {0x0000, 0x09f6, 0x2000};
		const int i = int(k);
		if (n < 0 || n > 99) return nullptr;
		const uint8_t *r = n < 50 ? ram + user[i] + lens[i] * n : data + rom[i] + lens[i] * (n - 50);
		*len = lens[i];
		return r[0] == lens[i] ? r : nullptr;
	}
	// The unit arrangement ($4979) configuration c brings, or -1.
	static int config_arrangement(const uint8_t *ram, const uint8_t *data, int c) {
		const uint8_t *r = config_record(ram, data, c);
		return r ? r[kArrangementByte] : -1;
	}
	// ... and the gate array's input select it brings ($4978, PORT1 bits 2-3: 0 and 1 the 4U serial and
	// parallel routings, 2 separate sources, where units C/D hear inputs 3/4), or -1.
	static int config_select(const uint8_t *ram, const uint8_t *data, int c) {
		const uint8_t *r = config_record(ram, data, c);
		return r ? r[kSelectByte] : -1;
	}
	// Over `ram` (a RAM copy, as Machine::ram_at gives it): what loading configuration c writes in the units'
	// areas, its bytes 17-162 from $4849, and the units' value pointers back on their areas (struct +$1E: an
	// edit points it at a buffer, $48EC, until the next load).
	static bool predict_config(uint8_t *ram, const uint8_t *data, int c) {
		const uint8_t *r = config_record(ram, data, c);
		if (!r) return false;
		uint8_t rec[kConfigLen];
		std::memcpy(rec, r, sizeof rec);   // (a user configuration's record is in the copy itself)
		std::memcpy(ram + (kUnitBase[0] - 0x4000), rec + 17, size_t(kConfigLen - 17));
		for (int u = 0; u < 4; u++) point(ram, u);
		return true;
	}
	// ... and loading preset n of kind k on unit u: its bytes from 17 on at the unit's base.
	static bool predict_preset(uint8_t *ram, const uint8_t *data, int u, PresetKind k, int n) {
		int len = 0;
		const uint8_t *r = u >= 0 && u < 4 ? preset_record(ram, data, k, n, &len) : nullptr;
		if (!r) return false;
		uint8_t rec[0x9e];
		std::memcpy(rec, r, size_t(len));
		std::memcpy(ram + (kUnitBase[u] - 0x4000), rec + 17, size_t(len - 17));
		point(ram, u);
		return true;
	}
	static void point(uint8_t *ram, int u) {
		const int s = 0x510d + u * 0x3c + 0x1e - 0x4000;
		ram[s] = uint8_t(kUnitBase[u] >> 8), ram[s + 1] = uint8_t(kUnitBase[u]);
	}
	// The units that take a preset of their own in an arrangement ($920F [M], as Engine::units_of): 0 and 5
	// one 4U preset on A; 1 and 4 2U presets on A and C; 2 1U on A and B and 2U on C; 3 1U on each unit.
	static int units_of(int arrangement) {
		switch (arrangement) {
		case 0: case 5: return 0x1;
		case 1: case 4: return 0x5;
		case 2: return 0x7;
		case 3: return 0xF;
		default: return 0;
		}
	}
	// The algorithm in unit u's area of a RAM copy (its first byte).
	static int area_algorithm(const uint8_t *ram, int u) { return u >= 0 && u < 4 ? ram[kUnitBase[u] - 0x4000] : -1; }

private:
	struct Raw {
		bool ok = false;
		int page = 0, place = 0, follows = -1;
		char own[33] = {}, title[33] = {};
	};

	static void lower(const char *s, int n, char *out) {
		int i = 0;
		for (; i < n && s[i]; i++) out[i] = char(std::tolower(uint8_t(s[i])));
		out[i] = 0;
	}
	// a word is the algorithm's own if it equals one of the words of its name, or several in a row run together
	// ("Hall" in "Hall Reverb", "TempoDelay" in "Tempo Delay"), case aside
	struct Words {
		char w[8][17];
		int n = 0;
	};
	static Words name_words(const char *name) {
		Words r;
		const char *p = name;
		while (*p && r.n < 8) {
			while (*p == ' ' || *p == '-' || *p == '/') p++;
			int k = 0;
			while (p[k] && p[k] != ' ' && p[k] != '-' && p[k] != '/') k++;
			if (k) lower(p, k < 16 ? k : 16, r.w[r.n++]);
			p += k;
		}
		return r;
	}
	static bool own_word(const Words &ws, const char *word, int n) {
		char w[33];
		lower(word, n < 32 ? n : 32, w);
		for (int i = 0; i < ws.n; i++) {
			char run[64] = {};
			for (int j = i; j < ws.n; j++) {
				std::strncat(run, ws.w[j], sizeof run - std::strlen(run) - 1);
				if (!std::strcmp(run, w)) return true;
			}
		}
		return false;
	}
	// "Env Levels (1-5)" and place 2 -> "Env Levels 3"; false if the title does not end in "(a-b)"
	static bool numbered(const char *title, int place, char *out, int size) {
		const char *open = std::strrchr(title, '(');
		int a = 0, b = 0;
		if (!open || std::sscanf(open, "(%d-%d)", &a, &b) != 2 || a + place > b) return false;
		int n = int(open - title);
		while (n > 0 && title[n - 1] == ' ') n--;
		std::snprintf(out, size_t(size), "%.*s %d", n, title, a + place);
		return true;
	}

	// A value's text is a number when, past spaces and a sign, it starts with a digit or a point ("2.81 sec",
	// "-99", "1:1", ".5"); a word otherwise ("Off", "Cntrl-1 MIDI Control#004"), and not empty.
	static bool word(const char *t) {
		while (*t == ' ') t++;
		if (*t == '+' || *t == '-') t++;
		while (*t == ' ') t++;
		return *t && !std::isdigit(uint8_t(*t)) && *t != '.';
	}
	// Field f of unit u a list? Every value drawn (the middle one first: a number there and it is not), its
	// texts kept as the names; the field's value back to `now` after.
	void list(PageReader &pr, int u, int f, int now, Algorithm *al) {
		Field &o = al->field[f];
		const int n = o.max - o.min + 1;
		if (n < 2 || n > kMostNames - al->names_used) return;
		PageReader::Field x;
		bool words = true;
		if (n > 2) {
			pr.set_value(u, f, o.min + n / 2);
			words = pr.field(u, f, &x) && word(x.reading);
		}
		for (int k = 0; k < n && words; k++) {
			pr.set_value(u, f, o.min + k);
			words = pr.field(u, f, &x) && word(x.reading);
			if (words) std::snprintf(al->names[al->names_used + k], kNameLen, "%s", x.reading);
		}
		pr.set_value(u, f, now);
		if (!words) {
			for (int k = 0; k < n; k++) al->names[al->names_used + k][0] = 0;
			return;
		}
		o.kind = Kind::Choice;
		o.first_name = uint8_t(al->names_used), o.names = uint8_t(n);
		al->names_used += n;
	}

	// The label rules, per algorithm:
	//   1. the field's name: its title (less a trailing '=') and its own name; with no own name, the label of
	//      the field whose value its own goes straight on from and "(fine)" (as the DP/4+ manual names those:
	//      "Left Input Delay Time (fine)"), or the title, with its place among the page's unnamed fields when
	//      there are several ("(a-b)" counted from a); with neither, the label of the page's first field and
	//      its place;
	//   2. the algorithm's own words at the front taken off, unless nothing or a number would be left, or the
	//      label is a title alone ("Tempo Control", not "Control");
	//   3. labels that two fields share get the first word of their page's first field in front, if not there,
	//      with the number after it when there is one ("Level" on the "MultiTap 2 Time=" page -> "MultiTap 2
	//      Level"; "MultiTap Level" there -> "MultiTap 2 Level").
	void name(Algorithm &al) {
		const Words ws = name_words(al.name);
		for (int f = 1; f <= al.last; f++) {
			Field &o = al.field[f];
			const Raw &r = raw_[f];
			if (!o.ok) continue;
			char title[33];
			std::snprintf(title, sizeof title, "%s", r.title);
			for (int n = int(std::strlen(title)); n > 0 && (title[n - 1] == '=' || title[n - 1] == ' ');) title[--n] = 0;
			char base[80] = {};
			bool keep = false;   // no words off the front
			const int before = r.follows >= 0 ? r.page + r.follows : -1;
			if (r.own[0]) {
				std::snprintf(base, sizeof base, "%s%s%s", title, title[0] ? " " : "", r.own);
			} else if (before >= 1 && before < f && al.field[before].ok) {
				std::snprintf(base, sizeof base, "%s (fine)", al.field[before].label);
				keep = true;
			} else if (title[0]) {
				int unnamed = 0, index = 0;
				for (int g = 1; g <= al.last; g++)
					if (raw_[g].ok && raw_[g].page == r.page && !raw_[g].own[0]) {
						if (g < f) index++;
						unnamed++;
					}
				if (unnamed < 2) std::snprintf(base, sizeof base, "%s", title), keep = true;
				else if (!numbered(title, index, base, sizeof base)) std::snprintf(base, sizeof base, "%s %d", title, index + 1);
			} else if (r.page != f && r.page >= 1 && al.field[r.page].ok) {
				std::snprintf(base, sizeof base, "%s %d", al.field[r.page].label, r.place + 1);
			} else {
				std::snprintf(base, sizeof base, "Field %d", f);
			}
			// the algorithm's own words off the front
			const char *p = base;
			for (; !keep;) {
				int k = 0;
				while (p[k] && p[k] != ' ') k++;
				if (!p[k] || !own_word(ws, p, k)) break;
				const char *rest = p + k + 1;
				if (!*rest || std::isdigit(uint8_t(*rest))) break;
				p = rest;
			}
			std::snprintf(o.label, sizeof o.label, "%s", p);
		}
		// shared labels: the page's first word in front
		bool shared[kMostFields] = {};
		for (int f = 1; f <= al.last; f++)
			for (int g = 1; g <= al.last; g++)
				if (f != g && al.field[f].ok && al.field[g].ok && !std::strcmp(al.field[f].label, al.field[g].label)) shared[f] = true;
		for (int f = 1; f <= al.last; f++) {
			if (!shared[f]) continue;
			const Raw &first = raw_[raw_[f].page >= 1 ? raw_[f].page : f];
			const char *src = first.title[0] ? first.title : first.own;
			int k = 0;
			while (src[k] && src[k] != ' ') k++;
			int n = k;   // the first word and the number after it
			if (src[k] == ' ' && std::isdigit(uint8_t(src[k + 1])))
				for (n = k + 1; src[n] && src[n] != ' ';) n++;
			Field &o = al.field[f];
			auto starts = [&](int len) { return !std::strncmp(o.label, src, size_t(len)) && (!o.label[len] || o.label[len] == ' '); };
			if (!k || starts(n)) continue;
			const char *rest = starts(k) ? o.label + k + (o.label[k] ? 1 : 0) : o.label;   // the word is there: the number after it
			char t[40];
			std::snprintf(t, sizeof t, "%.*s%s%s", n, src, *rest ? " " : "", rest);
			std::snprintf(o.label, sizeof o.label, "%s", t);
		}
	}

	Algorithm alg_[PageReader::kAlgorithms];
	Raw raw_[kMostFields];
};

}  // namespace dp4
