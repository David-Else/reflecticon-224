// The DVP-1's settings as the firmware holds them in its battery RAM, and how the panel changes
// them. Facts from the ROM and the owner's manual (korg-dvp1 notes 2026-12-08-0338 and its
// tools/dvp1_params.json, written from the ROM's parameter descriptor table at 0040; the
// owner's manual's BIT MAP), checked in the emulator:
//
//   8000-85FF  64 programs x 24 bytes, slot = (bank - 1) * 8 + (number - 1)
//   8700-8717  the edit buffer: the program being played (bytes 0-23)
//   8719-871E  parameters 81-88 (bytes 25-30): kept in battery RAM, never in a program
//   873B       the current slot; 8744 the selected parameter (BCD); 87BC the knob value when it
//              was selected (the pickup reference)
//   byte 23    b3 chorus, b2 unison, b1-b0 mode (0 vocoder, 1 harmonize, 2 int wave, 3 pitch shift)
//
// The VALUE EDITOR knob (AN2): K = curve[pot] (ROM 6D36, 0-127). An unsigned field becomes
// (K >> shift) & mask, a signed one ((K - 64) >> shift) & mask clamped to +-raw max, a note
// K / 2 + 22 clamped to 24-84; shift puts the mask's top bit at bit 6. After a parameter is
// selected, the first move counts only if K is more than 15 from 87BC. UP / DOWN step the value by
// one per press. Each mode accepts some parameter groups (the tens digit) and ignores the others:
// vocoder 1, 3, 4, 7, 8; int wave 1-4, 7, 8; harmonize 5, 7, 8; pitch shift 6, 7, 8.
#pragma once
#include "dvp1.hpp"
#include "keyplan.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace dvp1 {

enum FwMode { ModeVocoder = 0, ModeHarmonize = 1, ModeIntWave = 2, ModePitchShift = 3 };
constexpr int kMv = 1 << ModeVocoder, kMh = 1 << ModeHarmonize, kMi = 1 << ModeIntWave, kMp = 1 << ModePitchShift;
constexpr int kAllModes = kMv | kMh | kMi | kMp;
constexpr int kOff = 127;   // notes 1-5: off

struct ParamDef {
    int number;            // the panel's parameter number, 11-88
    int byte;              // record byte: 0-23 the edit buffer, 25-30 the globals (host 8700 + byte)
    uint8_t mask;
    bool is_signed, plus1, note;
    int raw_max;           // the field's largest magnitude (before plus1)
    int lo, hi;            // the value as the display shows it (notes: MIDI note numbers)
    bool global;           // 81-88: not stored with a program
    int modes;             // the modes whose groups include it (the firmware's acceptance)
    bool off_rule;         // notes 1-5: b5 = on, the knob's +-13 = off
};

// Every parameter, in panel order. Modes: the firmware accepts groups 1-4 in int wave, but the
// owner's manual marks 14-16 "vocoder mode only".
inline constexpr ParamDef kParams[] = {
    {11, 0, 0x1F, true, false, false, 15, -15, 15, false, kMv | kMi, false},   // formant shift
    {12, 0, 0x60, false, false, false, 2, 0, 2, false, kMv | kMi, false},      // kbd track
    {13, 1, 0x70, false, true, false, 7, 1, 8, false, kMv | kMi, false},       // window length
    {14, 2, 0x70, false, false, false, 7, 0, 7, false, kMv | kMi, false},      // breath bypass level
    {15, 3, 0x10, false, true, false, 1, 1, 2, false, kMv | kMi, false},       // level threshold
    {16, 3, 0x20, false, true, false, 1, 1, 2, false, kMv | kMi, false},       // pitch threshold
    {21, 1, 0x07, false, true, false, 7, 1, 8, false, kMi, false},             // internal waveform
    {31, 2, 0x0F, false, false, false, 15, 0, 15, false, kMv | kMi, false},    // pitch EG attack
    {32, 3, 0x0F, false, false, false, 15, 0, 15, false, kMv | kMi, false},    // pitch EG decay
    {33, 4, 0x10, false, true, false, 1, 1, 2, false, kMv | kMi, false},       // pitch EG polarity
    {34, 4, 0x0F, false, false, false, 15, 0, 15, false, kMv | kMi, false},    // pitch EG intensity
    {35, 5, 0x0F, false, false, false, 15, 0, 15, false, kMv | kMi, false},    // DCA EG attack
    {36, 6, 0x0F, false, false, false, 15, 0, 15, false, kMv | kMi, false},    // DCA EG release
    {41, 7, 0x0F, false, false, false, 15, 0, 15, false, kMv | kMi, false},    // MG frequency
    {42, 8, 0x0F, false, false, false, 15, 0, 15, false, kMv | kMi, false},    // MG delay
    {43, 9, 0x0F, false, false, false, 15, 0, 15, false, kMv | kMi, false},    // MG pitch
    {44, 10, 0x0F, false, false, false, 15, 0, 15, false, kMv | kMi, false},   // MG DCA
    {45, 11, 0x0F, false, false, false, 12, 0, 12, false, kMv | kMi, false},   // bend pitch
    {46, 11, 0x10, false, false, false, 1, 0, 1, false, kMv | kMi, false},     // bend formant
    {47, 12, 0x0F, false, false, false, 15, 0, 15, false, kMv | kMi, false},   // portamento time
    {48, 12, 0x10, false, false, false, 1, 0, 1, false, kMv | kMi, false},     // hold
    {51, 17, 0x7F, false, false, true, 84, 24, 84, false, kMh, false},         // key note
    {52, 16, 0x02, false, false, false, 1, 0, 1, false, kMh, false},           // key change
    {53, 16, 0x01, false, false, false, 1, 0, 1, false, kMh, false},           // chord memory
    {54, 18, 0x1F, true, false, false, 13, -12, 12, false, kMh, true},         // note 1
    {55, 19, 0x1F, true, false, false, 13, -12, 12, false, kMh, true},         // note 2
    {56, 20, 0x1F, true, false, false, 13, -12, 12, false, kMh, true},         // note 3
    {57, 21, 0x1F, true, false, false, 13, -12, 12, false, kMh, true},         // note 4
    {58, 22, 0x1F, true, false, false, 13, -12, 12, false, kMh, true},         // note 5
    {61, 13, 0x1F, true, false, false, 12, -12, 12, false, kMp, false},        // pitch shift coarse
    {62, 14, 0x7F, false, false, false, 99, 0, 99, false, kMp, false},         // pitch shift fine
    {71, 15, 0x03, false, true, false, 3, 1, 4, false, kAllModes, false},      // chorus speed
    {72, 15, 0x0C, false, true, false, 3, 1, 4, false, kAllModes, false},      // chorus intensity
    {73, 15, 0x30, false, true, false, 2, 1, 3, false, kAllModes, false},      // chorus effect
    {74, 13, 0x60, false, false, false, 3, 0, 3, false, kAllModes, false},     // unison detune
    {81, 25, 0x07, false, false, false, 7, 0, 7, true, kAllModes, false},      // gate threshold
    {82, 26, 0x70, false, false, false, 7, 0, 7, true, kAllModes, false},      // gate decay
    {83, 26, 0x0F, false, true, false, 15, 1, 16, true, kAllModes, false},     // MIDI channel
    {84, 28, 0x01, false, true, false, 1, 1, 2, true, kAllModes, false},       // MIDI enable
    {85, 28, 0x02, false, false, false, 1, 0, 1, true, kAllModes, false},      // omni
    {86, 29, 0x7F, false, false, true, 84, 24, 84, true, kAllModes, false},    // key window bottom
    {87, 30, 0x7F, false, false, true, 84, 24, 84, true, kAllModes, false},    // key window top
    {88, 28, 0x0C, false, false, false, 2, 0, 2, true, kAllModes, false},      // foot switch
};
constexpr int kNumParams = int(sizeof kParams / sizeof kParams[0]);

inline int param_index(int number) {
    for (int i = 0; i < kNumParams; i++)
        if (kParams[i].number == number) return i;
    return -1;
}

// RAM offsets (Unit::ram[0] = host 8000)
constexpr int kRamEdit = 0x700, kRamSlot = 0x73B, kRamSelected = 0x744, kRamKSel = 0x7BC, kRamMode = 0x7E0;
constexpr int kRomCurve = 0x6D36;   // the knob's 256-entry curve
constexpr int kRomFactory = 0x7A00; // the 64 factory programs (24 bytes each)

inline int lsb_of(uint8_t m) {
    int s = 0;
    while (s < 8 && !(m >> s & 1)) s++;
    return s;
}
inline int msb_of(uint8_t m) {
    int s = 7;
    while (s > 0 && !(m >> s & 1)) s--;
    return s;
}
inline int width_of(uint8_t m) { return msb_of(m) - lsb_of(m) + 1; }

// A parameter's value (display units) in a record whose byte k is rec[k] (k = 0..30).
inline int value_in(const uint8_t* rec, const ParamDef& d) {
    const uint8_t b = rec[d.byte];
    int f = (b & d.mask) >> lsb_of(d.mask);
    if (d.is_signed) {
        const int w = width_of(d.mask);
        if (f & (1 << (w - 1))) f -= 1 << w;
    }
    if (d.off_rule && !(b & 0x20)) return kOff;
    return f + (d.plus1 ? 1 : 0);
}
inline int value_of(const Unit& u, const ParamDef& d) { return value_in(u.ram + kRamEdit, d); }

// The value the firmware stores for knob value K (0-127). Notes 1-5: +-13 = off.
inline int knob_value(const ParamDef& d, int K) {
    if (d.note) return std::clamp(K / 2 + 22, d.lo, d.hi);
    const int s = 6 - msb_of(d.mask), l = lsb_of(d.mask);
    if (d.is_signed) {
        const int x = (K - 64) >> s;   // arithmetic shift (K - 64 may be negative)
        int f = (x & d.mask) >> l;
        const int w = width_of(d.mask);
        if (f & (1 << (w - 1))) f -= 1 << w;
        f = std::clamp(f, -d.raw_max, d.raw_max);
        if (d.off_rule && (f == 13 || f == -13)) return kOff;
        return f;
    }
    int f = ((K >> s) & d.mask) >> l;
    f = std::min(f, d.raw_max);
    return f + (d.plus1 ? 1 : 0);
}

// UP / DOWN order: the value itself; for notes 1-5, off sits at both ends (-13, +13).
inline int step_pos(const ParamDef& d, int v, int toward) {
    if (d.off_rule && v == kOff) return toward < 0 ? -13 : 13;
    return v;
}

// What the firmware holds, or a target (want: which fields matter; the rest are the firmware's).
struct Settings {
    int8_t slot = -1;     // 0-63, -1 = any
    int8_t mode = -1;     // FwMode, -1 = any
    int8_t chorus = -1, unison = -1;
    int16_t val[kNumParams] = {};
    uint64_t want = 0;    // bit i: val[i] matters
    bool operator==(const Settings& o) const {
        return slot == o.slot && mode == o.mode && chorus == o.chorus && unison == o.unison && want == o.want &&
               std::memcmp(val, o.val, sizeof val) == 0;
    }
};

inline bool read_settings(const Unit& u, Settings& s) {
    const uint8_t* e = u.ram + kRamEdit;
    const int slot = u.ram[kRamSlot];
    if (slot > 63) return false;
    s.slot = int8_t(slot);
    s.mode = int8_t(e[23] & 3);
    s.chorus = int8_t(e[23] >> 3 & 1);
    s.unison = int8_t(e[23] >> 2 & 1);
    for (int i = 0; i < kNumParams; i++) s.val[i] = int16_t(value_in(e, kParams[i]));
    s.want = (uint64_t(1) << kNumParams) - 1;
    return true;
}

// Settings from a 24-byte program record (the globals are not in it: not wanted).
inline Settings settings_of_record(const uint8_t* rec24, int slot) {
    uint8_t r[31] = {};
    std::memcpy(r, rec24, 24);
    Settings s;
    s.slot = int8_t(slot);
    s.mode = int8_t(r[23] & 3);
    s.chorus = int8_t(r[23] >> 3 & 1);
    s.unison = int8_t(r[23] >> 2 & 1);
    for (int i = 0; i < kNumParams; i++) {
        s.val[i] = int16_t(value_in(r, kParams[i]));
        if (!kParams[i].global) s.want |= uint64_t(1) << i;
    }
    return s;
}

// Whether `got` holds everything `want` asks for that the panel can reach in want's mode.
inline bool editable(const ParamDef& d, int mode) { return mode >= 0 && (d.modes >> mode & 1); }
inline bool same(const Settings& want, const Settings& got) {
    if (want.slot >= 0 && want.slot != got.slot) return false;
    const int mode = want.mode >= 0 ? want.mode : got.mode;
    if (want.mode >= 0 && want.mode != got.mode) return false;
    if (want.chorus >= 0 && want.chorus != got.chorus) return false;
    if (want.unison >= 0 && want.unison != got.unison) return false;
    for (int i = 0; i < kNumParams; i++)
        if ((want.want >> i & 1) && editable(kParams[i], mode) && want.val[i] != got.val[i]) return false;
    return true;
}

// The panel key ids (dvp1_panel.hpp): 8 * row + bit
enum KeyId {
    KNum1 = 0, KChorus = 8, KUnison = 9, KVocoder = 10, KHarmonize = 11, KIntWave = 12, KPitchShift = 13,
    KDown = 14, KUp = 15, KWrite = 16, KProgram = 17, KParameter = 18, KBankHold = 19
};
inline int mode_key(int mode) {
    switch (mode) {
    case ModeVocoder: return KVocoder;
    case ModeHarmonize: return KHarmonize;
    case ModeIntWave: return KIntWave;
    default: return KPitchShift;
    }
}

// The write switch: row 3 b7, 0 = ENABLE (the WRITE key's handler at 1A76 tests it).
inline void settings_write_switch(Unit& u, bool enable) { u.set_key(3, 7, enable); }

}  // namespace dvp1
