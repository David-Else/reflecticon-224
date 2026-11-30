// SP2016 emulator core. Port of tools/sim9.py (layout + run) and tools/bcvm2.py (VM), kept
// bit-exact with them (emu/check.sh compares against vectors the Python writes).
#include "sp2016.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>

namespace sp {

// ===========================================================================================
// Program table. Knob meanings come from the ROM's display strings and the notes; the base
// parameter sets are the ones the IR-pack comparisons used (tools/scoreboard9.py).
// Decay ranges are the ROM's own step counts (the `n fb 1e` call ahead of each decay handler); what each
// step shows on the unit is in tools/decay_display.py (note 2026-11-29-1932).
// ===========================================================================================
static const char* SMP = "samples";   // shown as ms at the machine rate
static const char* MS = "ms";         // one step = 40 samples (~1 ms)
static const char* RMXMS = "rmx";     // RMX decay: (value + 2) * 25 ms

const std::vector<ProgramDef>& programs() {
    static const std::vector<ProgramDef> P = {
        {"Room Reverb", "Room Reverb Plate Reverb.bin", 0, Kind::Segments,
         {{0x4b, 0x5a}, {0x6f, 0x8c}, {0xa1, 0xfa}, {0xfb, 0x122}, {0x13e, 0x1af}},
         {{0, 5}, {1, 0}, {2, 4}, {3, 0}, {4, 0}}, {},
         {{"Decay", 0, -1, 0, 11, 5, ""}, {"Pre-delay", 1, -1, 0, 19500, 0, SMP}, {"Position", 2, -1, 0, 6, 4, ""}},
         false, false, {}, "IR pack: corr 0.89-0.97", {}},
        {"Plate Reverb", "Room Reverb Plate Reverb.bin", 1, Kind::Segments,
         {{0x35e, 0x36d}, {0x382, 0x39f}, {0x3b4, 0x40d}, {0x40e, 0x42a}},
         {{0, 6}, {1, 0}, {2, 0}, {3, 0}, {4, 0}}, {},
         {{"Decay", 0, -1, 0, 11, 6, ""}, {"Pre-delay", 1, -1, 0, 19500, 0, SMP}},
         false, false, {}, "IR pack: corr 0.80-0.96", {}},
        {"Hi Density Plate", "Hi density plate.bin", 0, Kind::Segments,
         {{0x45, 0x54}, {0x69, 0x86}, {0x9b, 0x105}, {0x109, 0x125}},
         {{0, 9}, {1, 0}, {2, 0}, {3, 0}, {4, 0}}, {},
         {{"Decay", 0, -1, 0, 17, 9, ""}, {"Pre-delay", 1, -1, 0, 19500, 0, SMP}},
         false, false, {}, "IR pack: corr 0.82-0.96", {}},
        {"Stereo Room", "Stereo Room.bin", 0, Kind::Segments,
         {{0xd3, 0xde}, {0xfe, 0x104}, {0x15c, 0x1af}, {0x1af, 0x21c}, {0x237, 0x2b9}, {0x347, 0x38c},
          {0x3f7, 0x476}, {0x4e3, 0x4fd}, {0x53f, 0x583}, {0x5cb, 0x6a2}},
         {{0, 13}, {1, 9}, {2, 4}, {3, 24}, {4, 4}, {5, 4}, {6, 4}, {7, 8}, {8, 2}, {9, 0}},
         {8, 10, 12, 22, 24, 26},
         // segments end after their last statement's store (0x476, 0x4fd, 0x6a2; they stopped 1-3 bytes
         // short and left bytecode words 0x2a, 0x3c and 0x7d at their ROM values; IR score unchanged, note 2026-11-29-2230)
         // ranges: the ROM's own step counts (`n fb 1e`), which the manual's table agrees with (note 2026-11-29-2008)
         {{"Decay", 0, -1, 0, 33, 13, ""}, {"Position", 1, -1, 0, 13, 9, ""}, {"Room size", 2, -1, 0, 7, 4, ""},
          {"Pre-delay", 3, -1, 0, 249, 24, MS}, {"Low factor", 4, -1, 0, 12, 4, ""}, {"Low rolloff", 5, -1, 0, 9, 4, ""},
          {"High factor", 6, -1, 0, 8, 4, ""}, {"High rolloff", 7, -1, 0, 14, 8, ""}, {"Diffusion", 8, -1, 0, 2, 2, ""},
          {"Mono input", 9, -1, 0, 1, 0, ""}},
         false, false, {}, "IR pack: corr 0.73-0.93 (room size is vestigial in this ROM: its handler's value is never read)", {}},
        {"Gated Reverb", "Gated Reverb.bin", 0, Kind::Segments,
         // 0x532 runs to 0x5be: its last statement (0x5b0) sets word 78's k, the right channel's twin of
         // word 59; stopping at 0x5b5 left it at the ROM default and the loop gain went over 1 above step 23
         {{0x41f, 0x425}, {0x6b8, 0x6ef}, {0x48d, 0x4aa}, {0x4aa, 0x517}, {0x532, 0x5be}},
         {{0, 0}, {1, 50}, {2, 50}, {3, 16}, {4, 1}, {5, 4}, {6, 4}, {7, 4}, {8, 8}, {9, 0}},
         {8, 10},
         // ranges: the ROM's step counts (`n fb 1e`); decay 32 steps, 0.2-9.9 s. Threshold, attack and
         // release defaults are the program sheet's (50, 75, 50).
         {{"Threshold", 0, -1, 0, 99, 50, ""}, {"Gate attack", 1, -1, 0, 99, 75, ""}, {"Gate release", 2, -1, 0, 99, 50, ""},
          {"Decay", 3, -1, 0, 31, 16, ""}, {"Pre-delay", 4, -1, 0, 249, 1, MS}, {"Low factor", 5, -1, 0, 12, 4, ""},
          {"Low rolloff", 6, -1, 0, 9, 4, ""}, {"High factor", 7, -1, 0, 8, 4, ""}, {"High rolloff", 8, -1, 0, 14, 8, ""}},
         // the program sheet says MONO input, but this model reads both converters (the Long Hall match runs so)
         false, false, {}, "IR pack (Long Hall): corr 0.87-0.92; gate from the ROM's host loop (tick and level scale assumed)",
         {78, 122}},
        {"RMX Simulation +", "RMX Simulation plus.bin", 0, Kind::RMX, {},
         {{0, 6}, {1, 6}, {2, 0}, {3, 0}, {4, 39}, {5, 39}, {6, 0}, {7, 0}, {8, 0}}, {},
         // ranges: the ROM's for mono input (param 8 = 0): decay 29 steps, pre-delay 31,201 samples (note 2026-11-29-2230)
         // Program: 0 REVERSE (taps rising), 1 NONLIN (equal taps, alternating sign), 2 NATURAL (falling)
         {{"Decay", 0, 1, 0, 28, 6, RMXMS}, {"Pre-delay", 2, 3, 0, 31200, 0, SMP}, {"Diffusion", 4, 5, 0, 49, 39, ""},
          {"Program", 6, 7, 0, 2, 0, ""}},
         true, false, {11}, "IR pack (Famous Simulation): corr 0.76-0.82 at defaults", {}},
        {"Multi Tap Delay", "Multi tap delay.bin", 0, Kind::MultiTap, {},
         {{0, 14}, {1, 198}, {2, 0}, {3, 8}, {4, 0}, {5, 1}, {6, 0}, {7, 0}, {8, 0}, {9, 98}, {10, 0}, {11, 1}}, {},
         // stereo input (param 11 = 1). Last tap runs to the mono range (10-1200 ms): the IR pack's
         // 1000 ms fits in stereo. Envelope: 0 exp decr, 1 lin decr, 2 flat, 3 lin incr, 4 exp incr, 5 triangular.
         // Spacing: 5 constant, below 5 decreasing (5-1), above increasing (1-5). (note 2026-11-29-2230)
         // Last tap from 58 (300 ms): below that this model's tap addresses wrap (open, note 2026-11-29-2230).
         // Pre-delays: 41 steps of 5 ms (the ROM's range variable 26).
         {{"Taps", 0, -1, 0, 24, 14, ""}, {"Last tap", 1, -1, 58, 238, 198, ""}, {"Envelope", 2, -1, 0, 5, 0, ""},
          {"Spacing", 3, -1, 0, 10, 8, ""}, {"Pre-delay 1", 6, -1, 0, 40, 0, ""}, {"Pre-delay 2", 7, -1, 0, 40, 0, ""}},
         false, true, {}, "IR pack: 13 of 15 taps per channel; feedback fixed at zero", {}},
        // Program 4 of its ROM (microcode 0xc4f). Ranges: the ROM's `n fb 1e` step counts; defaults: the
        // ROM's parameter table. Decay shows 0.1-10 s (table 1,2,3,4,6,8,10,15,20,...,100 / 10); pre-delay
        // 2 ms steps (V10 = 80 p + 1); size shown p+1; low factor p-8 (the handler clamps it, min(V30, p));
        // low rolloff 50(p+1) Hz; high factor p-8; high rolloff (p+2)/2 kHz.
        {"Generic Reverb", "Generic Reverb General Programs.bin", 4, Kind::Generic, {}, {}, {},
         {{"Decay", 0, -1, 0, 16, 8, ""}, {"Position", 1, -1, 0, 13, 5, ""}, {"Room size", 2, -1, 0, 9, 4, ""},
          {"Pre-delay", 3, -1, 0, 50, 0, ""}, {"Low factor", 4, -1, 0, 12, 4, ""}, {"Low rolloff", 5, -1, 0, 9, 5, ""},
          {"High factor", 6, -1, 0, 8, 2, ""}, {"High rolloff", 7, -1, 0, 14, 14, ""}},
         false, false, {}, "no IR in the pack; Schroeder reverb, RT60 runs ~0.6x the shown decay at long settings", {}},
    };
    return P;
}

// ===========================================================================================
// ROM
// ===========================================================================================
static bool is_ucode(const std::vector<uint8_t>& b) {
    if (b.size() < 4) return false;
    int n = b[0];
    return n > 0 && (int)b.size() == 20 + 6 * n && b[1] == 0 && b[2] == 0 && b[3] == 0;
}

bool Rom::parse(const std::vector<uint8_t>& bytes) {
    d = bytes;
    progs.clear(); ucodes.clear(); pair.clear();
    std::vector<int> pend, lastu;
    std::map<int, int> m;
    auto assign = [&]() {
        for (size_t i = 0; i < pend.size(); i++)
            m[pend[i]] = lastu.size() == pend.size() ? lastu[i] : lastu[0];
    };
    size_t p = 0x20;
    while (p + 2 <= d.size()) {
        int L = d[p] << 8 | d[p + 1];
        if (L < 2 || L == 0xffff) break;
        size_t e = std::min(d.size(), p + L);
        Chunk c{(int)p, std::vector<uint8_t>(d.begin() + p + 2, d.begin() + std::max(e, p + 2))};
        if (is_ucode(c.body)) {
            ucodes.push_back(c);
            lastu.push_back((int)ucodes.size() - 1);
        } else {
            if (!lastu.empty() && !pend.empty()) { assign(); pend.clear(); }
            lastu.clear();
            progs.push_back(c);
            pend.push_back((int)progs.size() - 1);
        }
        p += L;
    }
    if (!pend.empty()) {
        if (!lastu.empty()) assign();
        else for (int pi : pend) m[pi] = (int)ucodes.size() - 1;
    }
    pair.assign(progs.size(), -1);
    for (auto& kv : m) pair[kv.first] = kv.second;
    return !progs.empty() && !ucodes.empty();
}

std::vector<Word> Rom::words(int u) const {
    const auto& b = ucodes[u].body;
    int n = b[0];
    std::vector<Word> W(n);
    for (int i = 0; i < n; i++) std::memcpy(W[i].data(), &b[11 + 6 * i], 6);
    return W;
}

// ===========================================================================================
// Bytecode VM (bcvm2.VM). Values are Python-like (unbounded) ints held in int64.
// ===========================================================================================
struct VMError : std::runtime_error { using std::runtime_error::runtime_error; };

static int64_t s16(int64_t v) { return (v & 0x8000) ? v - 0x10000 : v; }
static int64_t pyfloordiv(int64_t a, int64_t b) { int64_t q = a / b; if ((a % b != 0) && ((a < 0) != (b < 0))) q--; return q; }
static int64_t pyshr(int64_t a, int64_t n) { return n >= 63 ? (a < 0 ? -1 : 0) : (a >> n); }

struct VM {
    const std::vector<uint8_t>& c;
    int base;
    std::vector<Word>& W;
    std::map<int64_t, int64_t> P;
    int64_t V[32] = {};
    bool halt_ret = false;

    VM(const std::vector<uint8_t>& code, int b, std::vector<Word>& w) : c(code), base(b), W(w) {}

    int at(int64_t i) const {                     // Python c[i]
        int64_t n = c.size();
        if (i < 0) i += n;
        if (i < 0 || i >= n) throw VMError("index");
        return c[i];
    }
    int64_t be(int64_t i, int len) const {         // int.from_bytes(c[i:i+len]) with slice clipping
        int64_t n = c.size();
        if (i < 0) i = std::max<int64_t>(0, i + n);
        int64_t v = 0;
        for (int64_t j = i; j < std::min(n, i + len); j++) v = v << 8 | c[j];
        return v;
    }
    Word& word(int64_t w) {                        // one-based word number, Python negative wrap
        int64_t n = W.size(), j = w - 1;
        if (j < 0) j += n;
        if (j < 0 || j >= n) throw VMError("word");
        return W[j];
    }
    static int fld(int op) { return op == 0x00 || op == 0x01 ? 0 : (op == 0x08 || op == 0x09 ? 2 : 4); }

    static bool is_bin(int op) {
        switch (op) {
        case 0x03: case 0x0b: case 0x13: case 0x23: case 0x2b: case 0x63: case 0x9b:
        case 0xab: case 0xb3: case 0x1b: case 0x43: case 0x4b: case 0x7b: return true;
        }
        return false;
    }
    static int64_t bin(int op, int64_t a, int64_t b) {
        switch (op) {
        case 0x03: return a - b;
        case 0x0b: case 0x13: return a + b;
        case 0x23: case 0x9b: return a * b;
        case 0x2b: return (a < 0x100 || b < 0x100) ? a * b : (s16(a) * s16(b)) >> 15;
        case 0x63:
            if (b < 0x80) return b >= 48 ? 0 : a << b;   // only the low 16 bits are kept
            return pyshr(s16(a), b >= 0x8000 ? 0x10000 - b : 0x100 - b);
        case 0xab: return a & b;
        case 0xb3: return a | b;
        case 0x1b: return b ? pyfloordiv(a, b) : 0;
        case 0x43: return std::min(s16(a), s16(b));
        case 0x4b: return std::max(s16(a), s16(b));
        case 0x7b: return (a && 15 + b < 62 && 15 + b >= 0) ? pyfloordiv(int64_t(1) << (15 + b), a) : 0;
        }
        return 0;
    }
    static bool cmp(int op, int64_t a, int64_t b, bool& known) {
        known = true;
        switch (op) {
        case 0xdb: return a != b;
        case 0xcb: return a == b;
        case 0xeb: return a >= b;
        case 0xf3: return a <= b;
        case 0xe3: return a == b;   // equal: the "skip if unchanged" guards (Multi Tap)
        }
        known = false;
        return false;
    }

    void run(int start, int stop, int max_steps = 200000) {
        int64_t i = start - base, end = stop - base;
        std::vector<int64_t> st;
        std::vector<int64_t> calls;
        struct Loop { int64_t s, e, step, body; int alias; };
        std::map<int, Loop> loops;
        auto pop = [&]() { if (st.empty()) throw VMError("pop"); int64_t v = st.back(); st.pop_back(); return v; };
        int steps = 0;
        while (i < end || (!calls.empty() && halt_ret)) {
            if (++steps > max_steps) throw VMError("step limit");
            int op = at(i);
            bool known;
            if (op == 0x0f) { st.clear(); i += 1; }
            else if (op == 0x14) { st.push_back(at(i + 1)); i += 2; }
            else if (op == 0x1c) {
                if (st.empty() && (at(i + 1) == 0x0f || (i > 0 && at(i - 1) != 0x0f && halt_ret))) {
                    if (!calls.empty()) { i = calls.back(); calls.pop_back(); }
                    else if (halt_ret) return;
                    else i += 1;
                    continue;
                }
                st.push_back(be(i + 1, 2)); i += 3;
            }
            else if (op == 0x44 || op == 0x04 || op == 0x4c || op == 0x0c) {
                st.push_back(op == 0x44 ? 0 : op == 0x04 ? 1 : op == 0x4c ? 2 : 0xffff); i += 1;
            }
            else if (op == 0x1a && st.empty() && at(i - 1) != 0x0f) { i += 3 + be(i + 1, 2); continue; }
            else if ((op & 7) == 2 && !is_bin(op)) { st.push_back(V[op >> 3]); i += 1; }
            else if ((op & 7) == 6) {
                auto it = P.find(op >> 3);
                if (it == P.end()) throw VMError("param not given");
                st.push_back(it->second); i += 1;
            }
            else if ((op & 7) == 7 && op != 0x0f && !is_bin(op)) { P[op >> 3] = pop() & 0xffff; i += 1; }
            else if ((op & 7) == 5) {
                if (at(i + 1) == 0xff) {
                    int n = op >> 3;
                    auto it = loops.find(n);
                    if (it == loops.end()) throw VMError("next without for");
                    Loop lp = it->second;
                    int64_t cur;
                    if (lp.alias >= 0) { V[lp.alias] += lp.step; cur = V[lp.alias]; }
                    else { V[n] += lp.step; V[0] = V[n]; cur = V[n]; }
                    if ((lp.step > 0 && cur <= lp.e) || (lp.step < 0 && cur >= lp.e)) i = lp.body;
                    else { i += 3; loops.erase(it); }
                    continue;
                }
                V[op >> 3] = pop() & 0xffff; i += 1;
            }
            else if (op == 0x58) {
                auto it = P.find(pop());
                if (it == P.end()) throw VMError("param");
                st.push_back(it->second); i += 1;
            }
            else if (op == 0x61) {
                int64_t v = pop(), idx = pop();
                if (idx < -32 || idx >= 32) throw VMError("var index");
                V[idx < 0 ? idx + 32 : idx] = v & 0xffff; i += 1;
            }
            else if (op == 0x21 || op == 0x29) { pop(); i += 1; }      // word flag ops (logged only in Python)
            else if (op == 0x24) { st.push_back(0x7fff); i += 1; }
            else if (op == 0x00 || op == 0x08 || op == 0x10) {
                Word& w = word(pop());
                int f = fld(op);
                st.push_back(w[f] << 8 | w[f + 1]); i += 1;
            }
            else if (op == 0x28) { if (!st.empty()) st.pop_back(); i += 1; }
            else if (op == 0x01 || op == 0x09 || op == 0x11) {
                int64_t v = pop(), w = pop();
                Word& wd = word(w);
                int f = fld(op);
                v &= 0xffff;
                wd[f] = uint8_t(v >> 8); wd[f + 1] = uint8_t(v);
                i += 1;
            }
            else if (cmp(op, 0, 0, known), known) {
                int64_t b = pop(), a = pop();
                int64_t skip = be(i + 1, 3);
                i += 4;
                if (cmp(op, a, b, known)) i += skip;
            }
            else if (op == 0xfb) {
                int vv = at(i + 1);
                int64_t skip = be(i + 2, 3);
                int alias = -1;
                if (at(i + 2) && at(i + 3) == 0 && (vv & 7) == 4 && st.size() >= 3) {
                    alias = at(i + 2);
                    skip = be(i + 3, 2);
                } else if (be(i + 2, 2) != 0 || i + 4 > (int64_t)c.size()) {
                    if (!st.empty()) st.pop_back();        // short form `x fb nn`: host call
                    i += 2;
                    continue;
                }
                int64_t step = pop(), e = pop(), s = pop();
                // the bounds are signed: `0 to count - 1` with count 0 runs no times (RMX NONLIN / NATURAL)
                auto s16 = [](int64_t v) { v &= 0xffff; return v >= 0x8000 ? v - 0x10000 : v; };
                s = s16(s), e = s16(e);
                int n = vv >> 3;
                int64_t body = i + 5;
                if (alias >= 0) {
                    if (alias >= 32) throw VMError("alias");
                    V[alias] = s;
                } else { V[n] = s; V[0] = s; }
                if ((step > 0 && s > e) || (step < 0 && s < e)) i = body + skip;
                else { loops[n] = Loop{s, e, step, body, alias}; i = body; }
            }
            else if (op == 0x1b && st.empty()) {   // GOSUB, signed: subroutines may sit before the call
                calls.push_back(i + 3);
                int64_t off = be(i + 1, 2);
                i += 3 + (off >= 0x8000 ? off - 0x10000 : off);
            }
            else if (op == 0x83) { st.push_back((-pop()) & 0xffff); i += 1; }
            else if (op == 0x33) { int64_t v = pop(); st.push_back((v & 0x8000) ? (((v ^ 0xffff) + 1) & 0xffff) : v); i += 1; }
            else if (op == 0x8b) {
                int64_t tb = i + 3 + s16(be(i + 1, 2));
                int64_t k = pop();
                st.push_back(be(tb + 2 * k, 2)); i += 3;
            }
            else if (is_bin(op)) {
                if (st.size() < 2) { i += 1; continue; }
                int64_t b = pop(), a = pop();
                st.push_back(bin(op, a, b) & 0xffff); i += 1;
            }
            else throw VMError("unknown op");
        }
    }
};

static void run_seg(VM& vm, int s, int e) {
    try { vm.run(s, e); } catch (const VMError&) {}   // as prog9.words: a failing handler keeps its earlier stores
}

static inline int addr(const Word& w) { return w[4] << 8 | w[5]; }
static inline bool filler(int a) { return (a & 0x3ff) == 0x3ff; }

bool program_words(const Rom& rom, const ProgramDef& def, const std::vector<int>& knobs,
                   std::vector<Word>& W, std::vector<Word>& R, std::string& err) {
    if (def.prog >= (int)rom.progs.size() || rom.pair[def.prog] < 0) { err = "program not in this ROM"; return false; }
    const auto& pc = rom.progs[def.prog];
    W = rom.words(rom.pair[def.prog]);
    R = W;
    if (W.size() % 2) { err = "odd word count"; return false; }
    VM vm(pc.body, pc.off + 2, W);
    if (def.kind == Kind::Generic || def.kind == Kind::RMX)
        for (int i = 0; i < 32; i++) vm.P[i] = 0;
    for (auto& kv : def.params) vm.P[kv.first] = kv.second;
    for (size_t k = 0; k < def.knobs.size() && k < knobs.size(); k++) {
        vm.P[def.knobs[k].param] = knobs[k];
        if (def.knobs[k].param2 >= 0) vm.P[def.knobs[k].param2] = knobs[k];
    }
    switch (def.kind) {
    case Kind::Segments:
        for (auto& s : def.segs) run_seg(vm, s.first, s.second);
        for (int j : def.addr_up) {
            std::memcpy(&W[j + 1][4], &W[j][4], 2);
            std::memcpy(&W[j][4], &R[j][4], 2);
        }
        break;
    case Kind::Generic: {
        vm.V[10] = vm.P[3] * 80 + 1;
        vm.halt_ret = true;
        int end = pc.off + 2 + (int)pc.body.size() - 1;
        run_seg(vm, 0x827, end);            // DECAY / ROOM SIZE / PRE-DELAY chain, ends in LOW FACTOR / ROLLOFF
        run_seg(vm, 0xb31, end);            // HIGH FACTOR / HIGH ROLLOFF: the comb filters' k words (zero in ROM)
        run_seg(vm, 0x9f7, end);            // ROOM POSITION
        vm.halt_ret = false;
        for (int j : {62, 76}) { W[j][2] = 0x7f; W[j][3] = 0xff; }
        break;
    }
    case Kind::RMX:
        for (size_t o = 1; o < W.size(); o += 2) {
            int a = addr(W[o]);
            if (!filler(a)) {
                int v = (((addr(W[o - 1]) >> 10) & 7) << 13) + (a & 0x1fff);
                W[o][4] = uint8_t(v >> 8); W[o][5] = uint8_t(v);
            }
        }
        try {
            vm.run(0x6d2, 0x729);
            vm.halt_ret = true; vm.V[7] = 0;
            vm.run(0x3bc, 0x3ef);
            vm.halt_ret = false; vm.V[7] = 0;
            vm.run(0x482, 0x4a3);
            vm.run(0x52f, 0x58e);
        } catch (const VMError& e) { err = std::string("RMX handlers: ") + e.what(); return false; }
        W[1][2] = 0x7f; W[1][3] = 0xff;     // input gain: host call `fb 2d`, taken as 1
        break;
    case Kind::MultiTap:
        try {
            vm.run(0x9b, 0xd2);
            vm.V[1] = vm.P[0] + 1;          // TAPS PER CHANNEL's handler: count = setting + 1
            vm.run(0xd3, 0x53b);
            vm.V[30] = 0;                   // LAST TAP's handler (var 30 holds the last value it applied)
            vm.run(0x64c, 0x65d);
            vm.run(0x85c, 0x86d);           // 1 PRE DELAY and 2 PRE DELAY (vars 7 and 8)
            vm.run(0x890, 0x8a1);
        } catch (const VMError& e) { err = std::string("Multi Tap handlers: ") + e.what(); return false; }
        break;
    }
    return true;
}

// ===========================================================================================
// Layout (sim9.layout)
// ===========================================================================================
Layout layout(const std::vector<Word>& words, const std::vector<Word>& rom, bool rings,
              const std::vector<int>& no_strobe) {
    Layout L;
    int n = (int)words.size();
    L.n = n;
    std::vector<int> A(n), AR(n);
    for (int j = 0; j < n; j++) { A[j] = addr(words[j]); AR[j] = addr(rom[j]); }
    auto U = [&](int j) { return (words[j][0] >> 4) & 7; };
    auto Xb = [&](int j) { return words[j][0] >> 7; };
    auto dra = [&](int j) -> int {
        int e = j & ~1, o = j | 1;
        if (A[o] != AR[o]) return A[o];
        if (filler(A[o])) return -1;
        return (((A[e] >> 10) & 7) << 13) + (A[o] & 0x1fff);
    };
    auto ring = [&](int j) -> int { return rings ? (AR[j & ~1] >> 12) & 1 : 0; };
    auto reads = [&](int j) { int u = U(j); return u == 7 || (Xb(j) && u >= 1 && u <= 6); };
    auto mod = [n](int v) { return ((v % n) + n) % n; };

    L.op.resize(n); L.ra.resize(n); L.rb.resize(n); L.u.resize(n); L.x.resize(n); L.k.resize(n);
    L.src.resize(n); L.dw.assign(n, {}); L.sw.assign(n, {}); L.xr.assign(n, 0);
    std::vector<uint8_t> sread(n, 0);
    for (int j = 0; j < n; j++) {
        int o = words[j][0] & 15;
        L.op[j] = o == 1 ? 2 : o == 2 ? 1 : o;
        L.ra[j] = words[j][1] >> 4; L.rb[j] = words[j][1] & 15;
        L.u[j] = U(j); L.x[j] = Xb(j);
        L.k[j] = int16_t(words[j][2] << 8 | words[j][3]);
        int u = U(j);
        if ((u == 1 || u == 2) && !Xb(j)) L.src[j] = {1, uint8_t(u), 0};
        else if (reads(j)) {
            int a = dra(j);
            if (a >= 0) L.src[j] = {2, uint8_t(ring(j)), uint32_t(a)};
        } else if (Xb(j) && u == 0) {
            int r = (j + 2) % n;
            L.src[j] = {3, 0, uint32_t(AR[r] & 0x3ff)};
            sread[r] = 1;
        }
    }
    std::vector<uint8_t> rpair(n);
    for (int j = 0; j < n; j++) rpair[j] = reads(j & ~1) || reads(j | 1);
    auto skip = [&](int c) { return std::find(no_strobe.begin(), no_strobe.end(), c) != no_strobe.end(); };
    for (int c = 0; c < n; c++) {
        int top = AR[c] >> 13;
        if (top == 7 || skip(c)) continue;
        if (!((top >> 1) & 1)) {
            int o0 = (c - 1) | 1;
            for (int t = 0; t < n; t++) {
                int o = mod(o0 + 2 * t);
                if (!rpair[o] && dra(o) >= 0) { L.dw[mod(c - 4)].push_back({uint32_t(dra(o)), uint8_t(ring(o))}); break; }
            }
        }
        if (!(top & 1)) {
            int e0 = c % 2 == 0 ? c : c + 1;
            for (int e = e0; e < c + 2 * n + 2; e += 2) {
                int ee = e % n;
                if (!sread[ee] && !filler(A[ee]) && (A[ee] >> 10)) { L.sw[mod(c - 4)].push_back(uint32_t(A[ee] & 0x3ff)); break; }
            }
        }
    }
    for (int c = 0; c < n; c++)
        if (!((AR[c] >> 15) & 1)) L.xr[mod(c - 3)] = 1;
    return L;
}

// ===========================================================================================
// Machine (sim9.run)
// ===========================================================================================
std::vector<int> default_knobs(int p) {
    std::vector<int> k;
    for (auto& kd : programs()[p].knobs) k.push_back(kd.def);
    return k;
}

bool build(const Rom& rom, int p, const std::vector<int>& knobs, Setup& out, std::string& err) {
    const auto& P = programs();
    if (p < 0 || p >= (int)P.size()) { err = "no such program"; return false; }
    const ProgramDef& d = P[p];
    if (knobs.size() != d.knobs.size()) { err = "wrong number of knob values"; return false; }
    Setup s;
    s.program = p;
    for (size_t i = 0; i < knobs.size(); i++) s.knobs.push_back(std::max(d.knobs[i].lo, std::min(d.knobs[i].hi, knobs[i])));
    if (!program_words(rom, d, s.knobs, s.W, s.R, err)) return false;
    s.L = layout(s.W, s.R, d.rings, d.no_strobe);
    if (s.L.n > MAX_ROWS) { err = "program too long"; return false; }
    if (d.gate_words.size() == 2) {
        auto knob = [&](int param) {
            for (size_t i = 0; i < d.knobs.size(); i++)
                if (d.knobs[i].param == param) return s.knobs[i];
            for (auto& kv : d.params) if (kv.first == param) return kv.second;
            return 0;
        };
        const int t = knob(d.gate_params[0]), a = knob(d.gate_params[1]), r = knob(d.gate_params[2]);
        s.gate.w[0] = d.gate_words[0], s.gate.w[1] = d.gate_words[1];
        s.gate.close = (t + 1) * (t + 1), s.gate.open = 3 * (t + 1) * (t + 1);
        s.gate.up = 2 * a + 20, s.gate.down = 2 * r + 20;
    }
    out = std::move(s);
    return true;
}

Machine::Machine() {
    X_.assign(MAX_ROWS, 0); XV_.assign(MAX_ROWS, 0); k_.assign(MAX_ROWS, 0);
    dram_[0].assign(65536, 0); dram_[1].assign(65536, 0);
    sram_.assign(1024, 0);
}

bool Machine::load_rom(const std::vector<uint8_t>& bytes) {
    if (!rom_.parse(bytes)) { err_ = "not an SP2016 program ROM"; return false; }
    return true;
}

bool Machine::select(int p) {
    if (p < 0 || p >= (int)programs().size()) { err_ = "no such program"; return false; }
    if (!build(rom_, p, default_knobs(p), own_, err_)) return false;
    use(&own_, true);
    return true;
}

bool Machine::set_knob(int k, int v) {
    if (cur_->program < 0 || k < 0 || k >= (int)cur_->knobs.size()) return false;
    std::vector<int> knobs = cur_->knobs;
    knobs[k] = v;
    Setup s;
    if (!build(rom_, cur_->program, knobs, s, err_)) return false;
    const int oldn = cur_->L.n;
    own_ = std::move(s);
    use(&own_, false);
    if (own_.L.n != oldn) { std::fill(X_.begin(), X_.end(), 0); std::fill(XV_.begin(), XV_.end(), 0); }
    return true;
}

void Machine::use(const Setup* s, bool reset) {
    static const Setup none;
    const int oldn = cur_->L.n;
    cur_ = s ? s : &none;
    std::copy(cur_->L.k.begin(), cur_->L.k.end(), k_.begin());
    if (reset) { clear(); gate_g_ = 0x7fff, gate_t_ = 0, gate_peak_ = 0; }
    for (int w : cur_->gate.w)   // the gain, at most the ROM's own (0x7fff and 0x7ffd: open)
        if (w >= 0 && w < cur_->L.n) k_[size_t(w)] = std::min<int32_t>(gate_g_, cur_->L.k[size_t(w)]);
    else if (cur_->L.n != oldn) { std::fill(X_.begin(), X_.end(), 0); std::fill(XV_.begin(), XV_.end(), 0); }
}

void Machine::clear() {
    std::memset(reg_, 0, sizeof reg_);
    std::fill(X_.begin(), X_.end(), 0); std::fill(XV_.begin(), XV_.end(), 0);
    std::fill(dram_[0].begin(), dram_[0].end(), 0); std::fill(dram_[1].begin(), dram_[1].end(), 0);
    std::fill(sram_.begin(), sram_.end(), 0);
    ptr_ = 0;
}

void Machine::process(const float* inL, const float* inR, float* outL, float* outR, int ns) {
    const Layout& L_ = cur_->L;
    const int n = L_.n;
    if (cur_->program < 0 || n == 0) {
        for (int i = 0; i < ns; i++) outL[i] = outR[i] = 0;
        return;
    }
    const bool mono = programs()[cur_->program].mono_in;
    const Setup::Gate& G = cur_->gate;
    const int ps = 8, ph = ps - 2;
    int32_t* R = reg_;
    int32_t* X = X_.data();
    int32_t* XV = XV_.data();
    int32_t* D0 = dram_[0].data();
    int32_t* D1 = dram_[1].data();
    int32_t* S = sram_.data();
    for (int t = 0; t < ns; t++) {
        float fl = inL ? inL[t] : 0.f, fr = inR ? inR[t] : fl;
        if (mono) { fl = 0.5f * (fl + fr); fr = 0.f; }
        int32_t xl = (int32_t)(double(fl) * ONE), xr = (int32_t)(double(fr) * ONE);   // int() truncates, as Python
        if (gate_on_ && G.w[0] >= 0) {   // the host's gate loop, once per tick, on the reverb ahead of the gains
            gate_peak_ = std::max(gate_peak_, float(std::max(std::abs(X[G.w[0]]), std::abs(X[G.w[1]]))) / float(ONE));
            if (++gate_t_ >= GATE_TICK) {
                const double lv = double(gate_peak_) * GATE_FULL;
                if (lv < G.close) gate_g_ = std::max(0, gate_g_ - G.down);
                else if (lv > G.open) gate_g_ = std::min(0x7fff, gate_g_ + G.up);
                for (int w : G.w) k_[size_t(w)] = std::min<int32_t>(gate_g_, L_.k[size_t(w)]);
                gate_t_ = 0, gate_peak_ = 0;
            }
        }
        int32_t oL = 0, oR = 0;
        bool pL = false, pR = false;
        for (int s = 0; s < n; s++) {
            int j8 = s - ps; if (j8 < 0) j8 += n;
            // XPROD: the latched bus value (1.0 = 2^22) takes the Q15 coefficient's place
            int64_t P = (int64_t(X[j8]) * (L_.xr[j8] ? (XV[j8] >> 7) : k_[j8])) >> 15;
            int sm1 = s ? s - 1 : n - 1;
            int o = L_.op[sm1];
            int Ti = L_.rb[s];
            int64_t ra = R[L_.ra[s]], rb = R[Ti];
            int64_t Y = P;
            bool dst = true, has_out = false;
            int64_t outv = 0;
            switch (o) {
            case 0: Y = rb; dst = false; break;
            case 1: Y = ra; break;
            case 2: Y = P; break;
            case 3: case 8: Y = ra + rb; break;
            case 4: case 9: Y = P + ra; break;
            case 5: Y = ra - rb; break;
            case 6: outv = ra; has_out = true; Y = P; break;
            case 7: Y = ra - P; break;
            case 10: Y = ra >> 1; break;
            case 11: Y = -ra; break;
            case 12: Y = ra < 0 ? -ra : ra; break;
            case 13: Y = P < 0 ? -P : P; break;
            case 14: Y = ONE - 1; break;
            case 15: outv = ra; has_out = true; Y = P + ra; break;
            }
            if (o == 8 || o == 9) { int64_t m = (Y + ONE) % (2 * ONE); if (m < 0) m += 2 * ONE; Y = m - ONE; }
            else Y = std::max<int64_t>(-ONE, std::min<int64_t>(ONE - 1, Y));
            if (dst) R[Ti] = (int32_t)Y;
            int a = s - ph; if (a < 0) a += n;
            const Layout::Src& sc = L_.src[a];
            int32_t bus;
            switch (sc.kind) {
            case 0: bus = has_out ? (int32_t)outv : (int32_t)Y; break;
            case 1: bus = sc.sel == 1 ? xl : xr; break;
            case 2: bus = (sc.sel ? D1 : D0)[(ptr_ + sc.addr) & 0xffff]; break;
            default: bus = S[(ptr_ + sc.addr) & 0x3ff]; break;
            }
            X[a] = bus;
            int nx = a + 1 == n ? 0 : a + 1;
            if (L_.xr[nx]) XV[nx] = bus;
            for (auto& w : L_.dw[a]) (w.second ? D1 : D0)[(ptr_ + w.first) & 0xffff] = bus;
            for (auto wa : L_.sw[a]) S[(ptr_ + wa) & 0x3ff] = bus;
            int ud = L_.u[sm1];
            if (ud >= 3 && ud <= 6) {
                bool prim = ud <= 4;
                if (((ud == 3 || ud == 5) ? 1 : 0) != L_.x[sm1]) {
                    if (prim || !pL) { oL = bus; pL = pL || prim; }
                } else {
                    if (prim || !pR) { oR = bus; pR = pR || prim; }
                }
            }
        }
        outL[t] = float(double(oL) / ONE);
        outR[t] = float(double(oR) / ONE);
        ptr_ = (ptr_ - 1) & 0xffff;
    }
}

}  // namespace sp
