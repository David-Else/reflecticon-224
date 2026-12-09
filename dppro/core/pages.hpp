// dppro::Pages: what the DP Pro's OS shows, read on a SideCpu (unit.hpp) on the control thread, the DP/4
// PageReader's counterpart. Everything comes from the user's ROM and the OS's own code at run time: nothing here
// holds the firmware's texts.
//
//   the algorithms      42 descriptors at $5113A: name, id pair (+6/+8), entries (+$E count, +$10 list of 14-byte
//                       entries, +$16 offset table), variations (+$1A count, +$1C 16-byte records, name first)
//   an entry            its parameter record through $5869E(key, module, &rec): +2 type (4/5 word), +6/+8 lo/hi,
//                       +$A display format (low nibble 3: tabulated); its name and value texts from the Params
//                       page's own drawer ($19342 A / $197A2 B, op 0, line 2 "Name=Value") with the page set
//   the mixer           per chip and routing, the descriptor at $5110A + $18 * chip + 4 * routing, the same way
//   the lists           the Mod and LFO pages' fields as their page engine draws them ($17BA2 A / $17BDE B over the
//                       page state $200570 / $200610: +$12 the page, +$14 the page table, 6 bytes a page with its
//                       field cursor first); each chip's modulation destinations by walking its Dest field with
//                       the engine's own knob op, as dpmod lists does (research notes 2026-12-07-1915 §4-5).
//                       (The Mod page's destination Min/Max and Range fields print from a value cache only the
//                       screen's entry fills, so the machine formats those itself: plugin/dppro_machine.cpp.)
//   the effects         134 ROM presets of 340 bytes from $6261A, the name first; the routing names at $A04C6
//
// Research: notes 2026-12-07-1555 (the reader, checked against the panel on all 854 pages of each chip),
// 2026-12-07-1915 (the Mod pages and lists).
#pragma once
#include "engine.hpp"
#include "unit.hpp"
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace dppro {

class Pages {
public:
    struct Entry {
        std::string name;                 // as the page names it
        int lo = 0, hi = 0;               // the record's range
        bool wide = false;                // a word in the edit buffer
        uint16_t offset = 0;              // in its section of the edit buffer
        int number = -1;                  // entry byte +5: the parameter number Set Tweak stores
        int kind = 0;                     // 0 none (no record), 1 number, 2 tabulated (more than 41 values), 3 list
        std::vector<std::string> texts;   // a list's texts, lo..hi
    };
    struct Algorithm {
        std::string name;
        int family = 0, index = 0;
        std::vector<std::string> variations;
        std::vector<Entry> entries;
        bool read = false;
    };
    struct Dest {
        int code;
        std::string name;
    };
    static constexpr int kAlgorithms = 42, kRoutings = 6, kEffects = 134;

    // Copies the booted unit (before audio starts: nothing may run it meanwhile) and reads the tables that
    // need no drawing. false if the ROM does not look like OS 1.10.
    bool build(const Unit& u) {
        sc_.copy_from(u);
        base_.assign(sc_.m.ram.begin(), sc_.m.ram.begin() + kRam);
        cur_ = base_;
        Machine& m = sc_.m;
        for (int d = 0; d < kAlgorithms; d++) {
            const uint32_t desc = m.r32(0x5113A + 4 * uint32_t(d));
            if (desc < 0x400 || desc >= 0x100000) return false;
            Algorithm a;
            a.name = cstr(m.r32(desc), 32);
            a.family = m.r16(desc + 6);
            a.index = m.r16(desc + 8);
            const int nv = m.r16(desc + 0x1A);
            const uint32_t vt = m.r32(desc + 0x1C);
            for (int v = 0; v < nv && v < 64; v++) a.variations.push_back(cstr(m.r32(vt + 16 * uint32_t(v)), 32));
            algos_.push_back(std::move(a));
        }
        for (int r = 0; r < kRoutings; r++) routings.push_back(cstr(m.r32(0xA04C6 + 4 * uint32_t(r)), 24));
        for (int k = 0; k < kEffects; k++) effects.push_back(trim_both(cstr(0x6261A + 340 * uint32_t(k), 19)));
        for (int c = 0; c < 2; c++)
            for (int r = 0; r < kRoutings; r++) mixers_[c][r].family = -1;
        if (routings[0] != "Stereo: Serial") return false;
        read_lists();
        return !sources.empty();
    }

    const Algorithm& algorithm(int d) {
        Algorithm& a = algos_[size_t(d)];
        if (!a.read) read_entries(a, desc_of(d), 0, 1, -1);
        return a;
    }
    int find(int family, int index) const {
        for (int d = 0; d < kAlgorithms; d++)
            if (algos_[size_t(d)].family == family && algos_[size_t(d)].index == index) return d;
        return -1;
    }
    const Algorithm& mixer(int chip, int routing) {
        Algorithm& a = mixers_[chip][routing];
        if (a.family < 0) {
            a.family = 0;
            const uint32_t desc = sc_.m.r32(0x5110A + 0x18 * uint32_t(chip) + 4 * uint32_t(routing));
            a.name = cstr(sc_.m.r32(desc), 32);
            read_entries(a, desc, chip, 0, routing);
        }
        return a;
    }
    // The chip's modulation destinations with algorithm d under the routing: Off, the routing's mixer codes, then
    // codes 20 + entry, as the Dest field's knob walk gives them.
    const std::vector<Dest>& dests(int chip, int d, int routing) {
        const int key = (chip * kAlgorithms + d) * kRoutings + routing;
        auto it = dests_.find(key);
        if (it != dests_.end()) return it->second;
        std::vector<Dest>& out = dests_[key];
        restore(base_);
        Machine& m = sc_.m;
        const Algorithm& a = algos_[size_t(d)];
        m.w8(kEditBuf + uint32_t(kPresetIds[chip]), uint8_t(a.family));
        m.w8(kEditBuf + uint32_t(kPresetIds[chip]) + 1, uint8_t(a.index));
        m.w8(kEditBuf + kPresetRouting, uint8_t(routing));
        const uint32_t slot = kEditBuf + uint32_t(kPresetMod[chip]) + 0xE;
        for (uint32_t s = 0; s < 4; s++) m.w8(slot + 8 * s + 1, 0);   // every slot Off (the walk skips codes others use)
        const uint32_t st = mod_state(chip);
        set_mod_page(chip, 1);
        m.w8(m.r32(st + 0x14) + 6, 0);   // the Dest page's cursor on its first field, Dest
        bool ok = true;
        for (int i = 0, last = -1; i < 300 && ok; i++) {   // down to the end
            const int v = m.r8(slot + 1) & 0x7f;
            if (i && v == last) break;
            last = v;
            sc_.call(mod_handler(chip), {4, 0xFFFFFFFFu, 0}, &ok);
        }
        std::vector<bool> seen(128, false);
        for (int i = 0, last = -1; i < 300 && ok; i++) {   // then up, drawing each
            set_mod_page(chip, 1);
            sc_.call(mod_handler(chip), {0, 0xFFFFFFFFu, 0}, &ok);
            const int v = m.r8(slot + 1) & 0x7f;
            if (i && v == last) break;
            last = v;
            if (!seen[size_t(v)]) {
                seen[size_t(v)] = true;
                out.push_back({v, after(line(0), "=")});
            }
            sc_.call(mod_handler(chip), {3, 0xFFFFFFFFu, 0}, &ok);
        }
        return out;
    }

    std::vector<std::string> routings, effects;
    std::vector<std::string> sources, maps, methods, lfo_shapes, lfo_rates, lfo_phases;

    // A RAM copy (kRam bytes from $200000) to read values from, with the edit buffer `ebuf` over it (the
    // engine's Shown: newer than its RAM copy).
    void load(const uint8_t* ram, const uint8_t* ebuf) {
        std::memcpy(cur_.data(), ram, size_t(kRam));
        std::memcpy(cur_.data() + (kEditBuf - kRamBase), ebuf, size_t(kEditLen));
    }
    // The entries of section s (0 mixer, 1 algorithm) the chip's Params page shows for the loaded values: page
    // 0, then the OS's Next Page (which skips what it hides for these values) until the page stops moving.
    std::vector<bool> shown(int chip, int section, int count) {
        std::vector<bool> out(size_t(count), false);
        restore(cur_);
        Machine& m = sc_.m;
        const uint32_t st = chip ? 0x200AC8 : 0x200AA8;
        if (!params_draw(chip, section, 0)) return out;
        bool ok = true;
        for (int last = -1, j = 0; ok && j < 200; j++) {
            const int pg = m.r16(st + 2);
            if (pg == last) break;
            last = pg;
            if (pg < count) out[size_t(pg)] = true;
            sc_.call(params_handler(chip), {1, 0xFFFFFFFFu, 0}, &ok);
            if (ok) sc_.call(params_handler(chip), {0, 0, 0}, &ok);
        }
        return out;
    }
    // What the chip's Params page prints as the value of entry k of section s with the loaded values (the
    // modulation slots switched off, or a modulated entry prints "ModN"); "" if it draws none.
    std::string value_text(int chip, int section, int k) {
        restore(cur_);
        slots_off();
        if (!params_draw(chip, section, k)) return "";
        return after(line(1), "=");
    }
    // The same for a raw value v in place of the loaded one (Entry::offset, wide).
    std::string text_for(int chip, int section, const Entry& e, int k, int v) {
        restore(cur_);
        slots_off();
        put(chip, section, e, v);
        if (!params_draw(chip, section, k)) return "";
        return after(line(1), "=");
    }
    // The chip's Tweak knob name (its modulation block +1, 13 characters) in the loaded copy.
    std::string knob_name(int chip) const {
        std::string s;
        const uint8_t* p = cur_.data() + (kEditBuf - kRamBase) + kPresetMod[chip] + 1;
        for (int i = 0; i < 13 && p[i]; i++) s += (p[i] >= 0x20 && p[i] < 0x7f) ? char(p[i]) : ' ';
        return trim_both(s);
    }
    // The effect's name in the loaded copy (the edit buffer's first 19 characters).
    std::string effect_name() const {
        std::string s;
        const uint8_t* p = cur_.data() + (kEditBuf - kRamBase);
        for (int i = 0; i < 19 && p[i]; i++) s += (p[i] >= 0x20 && p[i] < 0x7f) ? char(p[i]) : ' ';
        return trim_both(s);
    }
    uint64_t last_cycles() const { return sc_.last_cycles; }

private:
    static uint32_t params_handler(int chip) { return chip ? 0x197A2u : 0x19342u; }
    static uint32_t mod_handler(int chip) { return chip ? 0x17BDEu : 0x17BA2u; }
    static uint32_t mod_state(int chip) { return chip ? 0x200610u : 0x200570u; }
    uint32_t desc_of(int d) { return sc_.m.r32(0x5113A + 4 * uint32_t(d)); }

    std::string cstr(uint32_t a, int n) {
        std::string s;
        for (int i = 0; i < n; i++) {
            const uint8_t c = sc_.m.r8(a + uint32_t(i));
            if (!c) break;
            s += (c >= 0x20 && c < 0x7f) ? char(c) : '#';
        }
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    }
    static std::string trim_both(std::string s) {
        while (!s.empty() && s.back() == ' ') s.pop_back();
        size_t i = 0;
        while (i < s.size() && s[i] == ' ') i++;
        return s.substr(i);
    }
    // the text after the first `key` in s, trimmed; "" if s has no key
    static std::string after(const std::string& s, const char* key) {
        const size_t q = s.find(key);
        return q == std::string::npos ? std::string() : trim_both(s.substr(q + std::strlen(key)));
    }
    std::string line(int l) { return cstr(0x2039C0 + 0x20 * uint32_t(l), 24); }
    void restore(const std::vector<uint8_t>& img) { std::memcpy(sc_.m.ram.data(), img.data(), size_t(kRam)); }
    void slots_off() {
        for (int c = 0; c < 2; c++)
            for (int s = 0; s < 4; s++) sc_.m.w8(0x2034F8 + 0xE8 * uint32_t(c) + 0x3A * uint32_t(s) + 0x1A, 0);
    }
    bool params_draw(int chip, int section, int page) {
        Machine& m = sc_.m;
        m.w32(0x2032E0, chip ? 0x3FF : 0x3FB);
        const uint32_t st = chip ? 0x200AC8 : 0x200AA8, rem = chip ? 0x200AEE : 0x200AE8;
        m.w16(st, uint16_t(section));
        m.w16(st + 2, uint16_t(page));
        m.w16(rem + 2 * uint32_t(section), uint16_t(page));
        bool ok = false;
        sc_.call(params_handler(chip), {0, 0, 0}, &ok);
        return ok;
    }
    void set_mod_page(int chip, int page) {
        sc_.m.w32(0x2032E0, chip ? 0x400 : 0x3FC);
        sc_.m.w8(mod_state(chip) + 0x12, uint8_t(page));
    }
    bool mod_draw(int chip, int page) {
        set_mod_page(chip, page);
        bool ok = false;
        sc_.call(mod_handler(chip), {0, 0xFFFFFFFFu, 0}, &ok);
        return ok;
    }
    void put(int chip, int section, const Entry& e, int v) {
        const uint32_t a = kEditBuf + uint32_t(section ? kPresetAlgo[chip] : kPresetMixer[chip]) + e.offset;
        if (e.wide) sc_.m.w16(a, uint16_t(v));
        else sc_.m.w8(a, uint8_t(v));
    }

    // entries of descriptor desc on the chip's page, section s; routing >= 0 sets the routing (the mixer)
    void read_entries(Algorithm& a, uint32_t desc, int chip, int section, int routing) {
        a.read = true;
        Machine& m = sc_.m;
        restore(base_);
        const int n = std::min<int>(m.r16(desc + 0xE), section ? kEntries : kMixEntries);
        const uint32_t list = m.r32(desc + 0x10), tab = m.r32(desc + 0x16);
        auto setup = [&] {
            if (routing >= 0) m.w8(kEditBuf + kPresetRouting, uint8_t(routing));
            else {
                m.w8(kEditBuf + uint32_t(kPresetIds[chip]), uint8_t(a.family));
                m.w8(kEditBuf + uint32_t(kPresetIds[chip]) + 1, uint8_t(a.index));
            }
            slots_off();
        };
        setup();
        const std::vector<uint8_t> ram0(m.ram.begin(), m.ram.begin() + kRam);
        for (int i = 0; i < n; i++) {
            Entry e;
            const uint32_t en = list + 14 * uint32_t(i);
            const int w0 = m.r16(en), w2 = m.r16(en + 2), w4 = m.r16(en + 4);
            e.number = m.r8(en + 5);
            e.offset = m.r16(tab + 4 * uint32_t(w4) + 6);
            const uint32_t slot = 0x2FFFF0;
            m.w32(slot, 0);
            bool ok = false;
            sc_.call(0x5869E, {uint32_t((w0 & 0xff) << 8 | (w2 & 0xff)), m.r32(0x589B2 + 4 * uint32_t(w0)), slot}, &ok);
            const uint32_t rec = ok ? m.r32(slot) : 0;
            restore(ram0);
            if (params_draw(chip, section, i)) e.name = trim_both(line(1).substr(0, line(1).find('=')));
            if (rec) {
                const int type = m.r16(rec + 2);
                e.wide = type == 4 || type == 5;
                e.lo = int16_t(m.r16(rec + 6));
                e.hi = int16_t(m.r16(rec + 8));
                const bool tab3 = (m.r16(rec + 0xA) & 0xF) == 3;
                e.kind = tab3 ? (e.hi - e.lo + 1 <= 41 ? 3 : 2) : 1;
                if (e.kind == 3)
                    for (int v = e.lo; v <= e.hi; v++) {
                        restore(ram0);
                        put(chip, section, e, v);
                        e.texts.push_back(params_draw(chip, section, i) ? after(line(1), "=") : std::string());
                    }
            }
            a.entries.push_back(std::move(e));
        }
        restore(base_);
    }

    // The Mod and LFO pages' lists, drawn by the page engine for each code (chip A, slot 1)
    void read_lists() {
        Machine& m = sc_.m;
        const uint32_t slot = kEditBuf + uint32_t(kPresetMod[0]) + 0xE;
        restore(base_);
        for (int v = 0; v < 16; v++) {
            m.w8(slot, uint8_t(v));
            sources.push_back(mod_draw(0, 0) ? after(line(0), "=") : std::string());
        }
        for (int v = 0; v < 10; v++) {
            m.w8(slot, uint8_t(v << 4));
            maps.push_back(mod_draw(0, 0) ? after(line(1), "Map=") : std::string());
        }
        for (int v = 0; v < 2; v++) {
            m.w8(slot + 1, uint8_t((v ? 0x80 : 0) | 1));   // ANA Inp Level (every routing has it on A)
            methods.push_back(mod_draw(0, 1) ? after(line(1), "Method=") : std::string());
        }
        // the LFO page: the first page past the slots' whose line 1 is LFO 1's
        restore(base_);
        int lfo_page = -1;
        const int pages = m.r8(mod_state(0) + 0x13) + 1;
        for (int p = 16; p < pages && p < 64 && lfo_page < 0; p++)
            if (mod_draw(0, p) && line(0).compare(0, 5, "LFO 1") == 0) lfo_page = p;
        if (lfo_page < 0) return;
        const uint32_t rate = kEditBuf + kPresetLfo, ps = rate + 1;
        for (int v = 0; v < 8; v++) {
            m.w8(ps, uint8_t(v));
            lfo_shapes.push_back(mod_draw(0, lfo_page) ? after(line(0), "Shape=") : std::string());
        }
        m.w8(ps, 0);
        for (int v = 0; v < 53; v++) {
            m.w8(rate, uint8_t(v));
            std::string t = mod_draw(0, lfo_page) ? after(line(1), "Rate=") : std::string();
            const size_t q = t.find(" Phase=");
            lfo_rates.push_back(trim_both(q == std::string::npos ? t : t.substr(0, q)));
        }
        m.w8(rate, 6);   // a tempo-synced rate: the page shows the phase only for those (codes below $14)
        for (int v = 0; v < 9; v++) {
            m.w8(ps, uint8_t(v << 4));
            lfo_phases.push_back(mod_draw(0, lfo_page) ? after(line(1), "Phase=") : std::string());
        }
        restore(base_);
    }

    SideCpu sc_;
    std::vector<uint8_t> base_, cur_;   // RAM copies (kRam): as booted, and the latest loaded
    std::vector<Algorithm> algos_;
    Algorithm mixers_[2][kRoutings];
    std::map<int, std::vector<Dest>> dests_;
};

}  // namespace dppro
