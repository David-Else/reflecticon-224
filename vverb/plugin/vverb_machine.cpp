#include "vverb_machine.hpp"
#include "vverb_panel.hpp"
#include "../core/vverb_unit.hpp"
#include "../core/sharc/sharc_jit.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>

namespace vverbplug {
namespace {

enum P { ProgA, ProgB, Combi, Inputs, Output, NumParams };
enum InputsChoice { InA, InAB };

// set_interpreted(): the checks' switch to the interpreter (not a setting; the output is the same)
std::atomic<bool> g_interpreted{false};
enum OutputChoice { OutA, OutB, OutAB };

// Each engine's settings as host parameters, one per NRPN number the firmware takes (its MIDI receive
// code, c00105fc: CC 99/98 choose the number, CC 6 then 38 the 14-bit value, which goes to the
// running algorithm's own handler, c0012fd8), on that engine's MIDI channel. The numbers are global: DECAY is 16 in every
// algorithm that has one. A parameter the running algorithm lacks reads blank. max: the largest
// any algorithm takes; the firmware clamps to its own. Names follow the unit's display.
struct Setting {
    int nrpn;
    const char* id;
    const char* name;    // the host's name
    const char* short_;  // its name in the editor's box
    int max;
    int group;
    const char* section = "";   // a sub-heading inside the box
};
// the editor's boxes, in the order they are stacked; which show depends on the running algorithm
enum Group {
    GLevels, GReverb, GEq, GEarly, GVverb, GTap1, GTap2, GTap3, GTap4, GDelay1, GDelay2, GDelay3, GXover, GFilter,
    GLfo, GVoices, GFeedback, GPan, GPhaser, GPhFilter, GEnv, GDyn, GTiming, GSideChain, GDetector, NumGroups
};
const char* const kGroupName[NumGroups] = {
    "Levels",   "Reverb",   "EQ",       "Early reflections", "V-Verb bands", "ER tap 1", "ER tap 2", "ER tap 3",
    "ER tap 4", "Delay 1",  "Delay 2",  "Delay 3",           "Crossover",    "Input EQ", "LFO",      "Voices",
    "Feedback", "Pan",      "Phaser",   "Phaser filters",    "Envelope",     "Dynamics", "Timing",   "Side-chain filter",
    "Detector and crossover"};
constexpr Setting kSettings[] = {
    {0, "dry", "Dry level", "Dry", 71, GLevels},
    {1, "fxLevel", "FX level", "FX level", 71, GLevels},
    {2, "erRev", "ER/reverb balance", "ER/Rev", 100, GLevels},
    {84, "modMix", "Mix (modulation)", "Mix", 100, GLevels},
    {85, "modGain", "Gain (modulation)", "Gain", 24, GLevels},
    {4, "predelay", "Pre-delay", "Pre-delay", 200, GReverb},
    {15, "size", "Size", "Size", 99, GReverb},
    {16, "decay", "Decay", "Decay", 100, GReverb},
    {17, "damp", "Damping", "Damping", 130, GReverb},
    {18, "diff", "Diffusion", "Diffusion", 29, GReverb},
    {19, "spread", "Spread", "Spread", 49, GReverb},
    {6, "revWidth", "Reverb width", "Width", 100, GReverb},
    {20, "attack", "Attack (reverb)", "Attack", 50, GReverb},
    {21, "density", "Density", "Density", 50, GReverb},
    {22, "rise", "Rise", "Rise", 50, GReverb},
    {25, "bass", "Bass multiplier", "Multiplier", 100, GReverb, "Bass"},
    {26, "bassFreq", "Bass frequency", "Frequency", 200, GReverb, "Bass"},
    {27, "modType", "Modulation type", "Type", 1, GReverb, "Modulation"},
    {28, "modDepth", "Modulation depth", "Depth", 49, GReverb, "Modulation"},
    {29, "modSpeed", "Modulation speed", "Speed", 99, GReverb, "Modulation"},
    {3, "erDelay", "ER delay", "Delay", 200, GEarly},
    {7, "erType", "ER type", "Type", 7, GEarly},
    {8, "erSize", "ER size", "Size", 99, GEarly},
    {9, "erDiff", "ER diffusion", "Diffusion", 29, GEarly},
    {5, "erWidth", "ER width", "Width", 100, GEarly},
    {13, "micDist", "Mic distance", "Mic distance", 4, GEarly},
    {14, "material", "Material", "Material", 11, GEarly},
    {10, "loCut", "Low cut", "Low cut", 200, GEq},
    {11, "hiFreq", "High frequency", "High freq", 130, GEq},
    {12, "hiGain", "High gain", "High gain", 40, GEq},
    {30, "revLoCut", "Reverb low cut", "Low cut", 200, GEq, "Reverb"},
    {31, "revHiFreq", "Reverb high frequency", "High freq", 130, GEq, "Reverb"},
    {32, "revHiGain", "Reverb high gain", "High gain", 40, GEq, "Reverb"},
    {33, "loDecay", "Low decay", "Low", 100, GVverb, "Decay"},
    {34, "midDecay", "Mid decay", "Mid", 100, GVverb, "Decay"},
    {35, "hiDecay", "High decay", "High", 100, GVverb, "Decay"},
    {36, "loXover", "Low crossover", "Low", 400, GVverb, "Crossover"},
    {37, "midXover", "Mid crossover", "Mid", 400, GVverb, "Crossover"},
    {38, "hiXover", "High crossover", "High", 400, GVverb, "Crossover"},
    {48, "plDelay1", "Plate ER tap 1 delay", "Delay", 500, GTap1},
    {40, "plGain1", "Plate ER tap 1 gain", "Gain", 100, GTap1},
    {44, "plBal1", "Plate ER tap 1 balance", "Balance", 100, GTap1},
    {49, "plDelay2", "Plate ER tap 2 delay", "Delay", 500, GTap2},
    {41, "plGain2", "Plate ER tap 2 gain", "Gain", 100, GTap2},
    {45, "plBal2", "Plate ER tap 2 balance", "Balance", 100, GTap2},
    {50, "plDelay3", "Plate ER tap 3 delay", "Delay", 500, GTap3},
    {42, "plGain3", "Plate ER tap 3 gain", "Gain", 100, GTap3},
    {46, "plBal3", "Plate ER tap 3 balance", "Balance", 100, GTap3},
    {51, "plDelay4", "Plate ER tap 4 delay", "Delay", 500, GTap4},
    {43, "plGain4", "Plate ER tap 4 gain", "Gain", 100, GTap4},
    {47, "plBal4", "Plate ER tap 4 balance", "Balance", 100, GTap4},
    {60, "dlPre1", "Delay 1 pre-delay", "Pre-delay", 350, GDelay1},
    {61, "dlTime1", "Delay 1 time", "Delay", 600, GDelay1},
    {62, "dlFb1", "Delay 1 feedback", "Feedback", 200, GDelay1},
    {63, "dlGain1", "Delay 1 gain", "Gain", 100, GDelay1},
    {67, "dlBal1", "Delay 1 balance", "Balance", 100, GDelay1},
    {64, "dlLo1", "Delay 1 low gain", "Low", 100, GDelay1},
    {65, "dlMid1", "Delay 1 mid gain", "Mid", 100, GDelay1},
    {66, "dlHi1", "Delay 1 high gain", "High", 100, GDelay1},
    {68, "dlPre2", "Delay 2 pre-delay", "Pre-delay", 350, GDelay2},
    {69, "dlTime2", "Delay 2 time", "Delay", 600, GDelay2},
    {70, "dlFb2", "Delay 2 feedback", "Feedback", 200, GDelay2},
    {71, "dlGain2", "Delay 2 gain", "Gain", 100, GDelay2},
    {75, "dlBal2", "Delay 2 balance", "Balance", 100, GDelay2},
    {72, "dlLo2", "Delay 2 low gain", "Low", 100, GDelay2},
    {73, "dlMid2", "Delay 2 mid gain", "Mid", 100, GDelay2},
    {74, "dlHi2", "Delay 2 high gain", "High", 100, GDelay2},
    {76, "dlPre3", "Delay 3 pre-delay", "Pre-delay", 300, GDelay3},
    {77, "dlTime3", "Delay 3 time", "Delay", 600, GDelay3},
    {78, "dlFb3", "Delay 3 feedback", "Feedback", 200, GDelay3},
    {79, "dlGain3", "Delay 3 gain", "Gain", 100, GDelay3},
    {83, "dlBal3", "Delay 3 balance", "Balance", 100, GDelay3},
    {80, "dlLo3", "Delay 3 low gain", "Low", 100, GDelay3},
    {81, "dlMid3", "Delay 3 mid gain", "Mid", 100, GDelay3},
    {82, "dlHi3", "Delay 3 high gain", "High", 100, GDelay3},
    {56, "xoLoFreq", "Crossover low frequency", "Low freq", 200, GXover},
    {57, "xoLoType", "Crossover low type", "Low type", 2, GXover},
    {58, "xoHiFreq", "Crossover high frequency", "High freq", 130, GXover},
    {59, "xoHiType", "Crossover high type", "High type", 2, GXover},
    {52, "eq1LoFreq", "Input EQ low frequency", "Low freq", 200, GFilter},
    {53, "eq1LoGain", "Input EQ low gain", "Low gain", 40, GFilter},
    {54, "eq1HiFreq", "Input EQ high frequency", "High freq", 130, GFilter},
    {55, "eq1HiGain", "Input EQ high gain", "High gain", 40, GFilter},
    {109, "eq2LoFreq", "Feedback EQ low frequency", "Low freq", 200, GFeedback, "EQ"},
    {110, "eq2LoGain", "Feedback EQ low gain", "Low gain", 40, GFeedback, "EQ"},
    {111, "eq2HiFreq", "Feedback EQ high frequency", "High freq", 130, GFeedback, "EQ"},
    {112, "eq2HiGain", "Feedback EQ high gain", "High gain", 40, GFeedback, "EQ"},
    {95, "speed", "Speed", "Speed", 199, GLfo},
    {101, "depth", "Depth", "Depth", 100, GLfo},
    {105, "wave", "Wave", "Wave", 100, GLfo},
    {103, "phase", "Phase", "Phase", 86, GLfo},
    {87, "chMode", "Chorus mode", "Mode", 3, GVoices},
    {86, "stSpread", "Stereo spread", "Stereo spread", 100, GVoices},
    {96, "modDelay", "Modulation delay", "Mod delay", 160, GVoices},
    {97, "chPredelay", "Chorus pre-delay", "Pre-delay", 50, GVoices},
    {98, "dlySpread", "Delay spread", "Delay spread", 100, GVoices},
    {106, "chFeedback", "Chorus feedback", "Feedback", 200, GFeedback},
    {107, "chLfoMod", "Chorus feedback LFO modulation", "LFO mod", 100, GFeedback},
    {108, "crossfade", "Cross-feedback", "Cross-feedback", 100, GFeedback},
    {99, "pan", "Pan", "Pan", 2, GPan},
    {100, "panSpeed", "Pan speed", "Speed", 99, GPan},
    {88, "stages", "Phaser stages", "Stages", 8, GPhaser},
    {89, "reson", "Resonance", "Resonance", 100, GPhaser},
    {90, "color", "Color", "Color", 99, GPhaser},
    {102, "range", "Range", "Range", 99, GPhaser},
    {104, "resMod", "Resonance modulation", "Res mod", 200, GPhaser},
    {91, "phLoCut", "Phaser low cut", "Low cut", 200, GPhFilter},
    {92, "phHiCut", "Phaser high cut", "High cut", 130, GPhFilter},
    {93, "resLoCut", "Resonance low cut", "Res low cut", 200, GPhFilter},
    {94, "resHiCut", "Resonance high cut", "Res high cut", 130, GPhFilter},
    {113, "envLfoMod", "Envelope LFO modulation", "LFO mod", 100, GEnv},
    {114, "envAttack", "Envelope attack", "Attack", 200, GEnv},
    {115, "envHold", "Envelope hold", "Hold", 330, GEnv},
    {116, "envRelease", "Envelope release", "Release", 200, GEnv},
    {117, "thresh", "Threshold", "Threshold", 120, GDyn},
    {118, "ratio", "Ratio", "Ratio", 15, GDyn},
    {119, "knee", "Knee", "Knee", 10, GDyn},
    {120, "makeup", "Make-up gain", "Make-up", 60, GDyn},
    {121, "cmpAttack", "Compressor attack", "Attack", 200, GTiming},
    {122, "cmpHold", "Compressor hold", "Hold", 200, GTiming},
    {123, "cmpRelease", "Compressor release", "Release", 230, GTiming},
    {124, "lookahead", "Look-ahead", "Look-ahead", 10, GTiming},
    {130, "cmpMode", "Compressor mode", "Mode", 20, GDetector},
    {125, "filter", "Side-chain filter", "Type", 5, GSideChain},
    {126, "filtFreq", "Filter frequency", "Filter freq", 400, GSideChain},
    {127, "filtGain", "Filter gain", "Filter gain", 40, GSideChain},
    {128, "filtQ", "Filter Q", "Filter Q", 50, GSideChain},
    {129, "trans", "Transient", "Transient", 200, GDetector},
    {131, "xMode", "X-mode", "X-mode", 6, GDetector},
    {132, "xFreq", "X-frequency", "X-freq", 400, GDetector},
};
constexpr int NumSettings = int(sizeof kSettings / sizeof kSettings[0]);
constexpr int kMaxNrpn = 133;
// The tail told: one figure for the machine, covering the factory memories and combis as they are
// (a combi with its own routing): the kit's tail check over all 301 rings 12.2 s at most (memory 130
// WIDE SPACE) [E: check_machine --preset-tails], and the figure is that rounded up to 10 s, or 30 s
// if under it (shared/README.md, Tails). Settings pushed to their extremes
// ring longer (check_machine --extremes); the arrangement is extended for those.
constexpr double kTailSeconds = 30;
constexpr int NumAll = NumParams + 2 * NumSettings;
constexpr size_t pidx(int e, size_t i) { return size_t(NumParams) + size_t(e) * size_t(NumSettings) + i; }

// Which algorithms take each NRPN number (bit = algorithm number, as kAlgorithmName), from the
// v1.2 firmware's tables below; only the help text uses it, the machine reads the tables at run time.
constexpr const char* kAlgorithmName[14] = {"V-Verb", "Hall",   "Cathedral", "Theater", "Gold Plate", "Ambience", "Gated",
                                            "Reverse", "Delay", "Xover",     "Chorus",  "Phaser",     "Tremolo",  "Compressor"};
struct AlgMask {
    int nrpn;
    uint16_t algs;
};
constexpr AlgMask kAlgsOf[] = {
    {0,0x03ff}, {1,0x03ff}, {2,0x001f}, {3,0x000f}, {4,0x00ff}, {5,0x0001}, {6,0x0001}, {7,0x000f},
    {8,0x000f}, {9,0x001f}, {10,0x00ff}, {11,0x00ff}, {12,0x00ff}, {13,0x0001}, {14,0x0001}, {15,0x00ff},
    {16,0x00ff}, {17,0x001e}, {18,0x00ff}, {19,0x002a}, {20,0x0048}, {21,0x0040}, {22,0x0080}, {25,0x00de},
    {26,0x00c6}, {27,0x001f}, {28,0x001f}, {29,0x001f}, {30,0x0001}, {31,0x0001}, {32,0x0001}, {33,0x0001},
    {34,0x0001}, {35,0x0001}, {36,0x0001}, {37,0x0001}, {38,0x0001}, {40,0x0010}, {41,0x0010}, {42,0x0010},
    {43,0x0010}, {44,0x0010}, {45,0x0010}, {46,0x0010}, {47,0x0010}, {48,0x0010}, {49,0x0010}, {50,0x0010},
    {51,0x0010}, {52,0x0500}, {53,0x0500}, {54,0x0500}, {55,0x0500}, {56,0x0200}, {57,0x0200}, {58,0x0200},
    {59,0x0200}, {60,0x0300}, {61,0x0300}, {62,0x0300}, {63,0x0300}, {64,0x0200}, {65,0x0200}, {66,0x0200},
    {67,0x0300}, {68,0x0300}, {69,0x0300}, {70,0x0300}, {71,0x0300}, {72,0x0200}, {73,0x0200}, {74,0x0200},
    {75,0x0300}, {76,0x0200}, {77,0x0200}, {78,0x0200}, {79,0x0200}, {80,0x0200}, {81,0x0200}, {82,0x0200},
    {83,0x0200}, {84,0x1c00}, {85,0x1c00}, {86,0x0400}, {87,0x0400}, {88,0x0800}, {89,0x0800}, {90,0x0800},
    {91,0x0800}, {92,0x0800}, {93,0x0800}, {94,0x0800}, {95,0x1c00}, {96,0x0400}, {97,0x0400}, {98,0x0400},
    {99,0x0400}, {100,0x0400}, {101,0x0800}, {102,0x0800}, {103,0x1c00}, {104,0x0800}, {105,0x1c00},
    {106,0x0400}, {107,0x0400}, {108,0x0400}, {109,0x0500}, {110,0x0500}, {111,0x0500}, {112,0x0500},
    {113,0x1c00}, {114,0x1c00}, {115,0x1c00}, {116,0x1c00}, {117,0x2000}, {118,0x2000}, {119,0x2000},
    {120,0x2000}, {121,0x2000}, {122,0x2000}, {123,0x2000}, {124,0x2000}, {125,0x2000}, {126,0x2000},
    {127,0x2000}, {128,0x2000}, {129,0x2000}, {130,0x2000}, {131,0x2000}, {132,0x2000},
};

// The firmware's parameter tables (v1.2 RAM; core/SOURCE.md), indexed by its algorithm number
// (c0200814[engine]): per slot {max, NRPN number, ...}, `stride` words each. The values themselves
// are at c0213d3c[engine * 30 + slot]. Read, never written.
struct AlgTable {
    uint32_t desc;
    int count, stride;
};
constexpr AlgTable kAlgTables[14] = {
    {0xC003EF34, 30, 6}, {0xC003E9BC, 21, 6}, {0xC003E12C, 20, 6}, {0xC003FA6C, 21, 6}, {0xC0209230, 28, 6},
    {0xC003DF84, 10, 6}, {0xC003F2EC, 13, 6}, {0xC003F894, 12, 6}, {0xC003EC7C, 20, 6}, {0xC003FEBC, 30, 6},
    {0xC003E3D4, 27, 6}, {0xC003F5C4, 19, 6}, {0xC003FD2C, 9, 6},  {0xC003E794, 16, 5},
};
constexpr uint32_t kAlgorithm = 0xC0200814, kValues = 0xC0213D3C;

// The display's text for a value: each algorithm's routine that draws one slot's value on the edit
// page, (column, row, slot, style), indexed as kAlgTables. It formats c0213d3c[c0200810 * 30 + slot]
// (c0200810: the engine being edited) and draws the number and its units through c000055c
// (x, y, text, length, style), which is caught instead of run; the value row's y is c003dc48[row] + 1.
constexpr uint32_t kDrawValue[14] = {0xC001DD60, 0xC001AD10, 0xC0014CD4, 0xC00251C8, 0xC0021050,
                                     0xC0013A88, 0xC001FC04, 0xC0023E5C, 0xC001C570, 0xC0027DC4,
                                     0xC00167F4, 0xC0022828, 0xC0026AEC, 0xC0019598};
constexpr uint32_t kDrawText = 0xC000055C, kEditEngine = 0xC0200810, kValueRowY = 0xC003DC48;
constexpr int kTextLen = 23;
// Settings whose every value the display names (ER type, material, modulation type, crossover
// slopes, chorus mode, pan, side-chain filter, X-mode): the editor lists the running algorithm's
// names, made by the same drawing code, up to the slot's own maximum in the firmware's table
// (past it the routine reads a neighbouring table).
constexpr int kNamedNrpn[] = {7, 14, 27, 57, 59, 87, 99, 125, 130, 131};
constexpr int kNamed = int(sizeof kNamedNrpn / sizeof kNamedNrpn[0]);
constexpr int setting_index(int nrpn) {
    for (int i = 0; i < NumSettings; i++)
        if (kSettings[i].nrpn == nrpn) return i;
    return -1;
}
// the longest list: the largest maximum the firmware's tables give these settings (MATERIAL's 11), plus one
constexpr int max_names() {
    int n = 0;
    for (int nrpn : kNamedNrpn) n = std::max(n, kSettings[setting_index(nrpn)].max + 1);
    return n;
}
constexpr int kMaxNames = max_names();

// The DSP's audio words: 32-bit two's complement, full scale 2^31 (an input of 0x20000000 is a
// quarter of full scale). The converters are 24-bit [assumed from the unit's 24-bit/96 kHz
// specification]: an input sample keeps its top 24 bits, as a 24-bit ADC would deliver it.
constexpr double kFull = 2147483648.0;
inline uint32_t to_word(float x) {
    const double v = std::clamp(double(x), -1.0, 1.0 - 1.0 / 8388608.0) * kFull;
    return uint32_t(int32_t(std::floor(v / 256.0)) * 256);
}
inline float from_word(uint32_t w) { return float(double(int32_t(w)) / kFull); }

// What the control thread asks for; the thread running the unit sends it to the firmware as MIDI.
struct Want {
    int prog[2] = {1, 2};
    int combi = 0;
    bool interpret = false;
    std::array<std::array<int16_t, NumSettings>, 2> set;   // per engine: settings the host has changed (-1: none asked)
    std::array<std::array<uint32_t, NumSettings>, 2> gen{};   // and which move of the host's each is (a new one is sent even at the same value)
    uint32_t prog_gen[2] = {0, 0}, combi_gen = 0;   // which move of the host's the memories and combi are (a new one loads)
    uint32_t serial = 0;   // which set_params() asked for it (not compared)
    Want() { set[0].fill(-1), set[1].fill(-1); }
    bool operator==(const Want& o) const {
        return prog[0] == o.prog[0] && prog[1] == o.prog[1] && combi == o.combi && interpret == o.interpret;
    }
};

// The firmware's current memories and routing, read from its RAM after each block (observation).
struct Seen {
    uint32_t single[2] = {0, 0};
    uint32_t routing = 0;
};

// The display's text for engine e's setting i at value v, from the firmware's own drawing code;
// false if it could not be had now (the core mid-instruction) or drew nothing on the value row.
struct Caught {
    vv7::System* sys;
    uint32_t y;
    int n;
    struct Part {
        uint32_t x;
        char s[16];
    } part[6];
};
void catch_text(void* ctx, const uint32_t r[4]) {
    Caught& c = *static_cast<Caught*>(ctx);
    if (r[1] != c.y || c.n >= 6) return;
    Caught::Part& p = c.part[c.n++];
    p.x = r[0];
    uint32_t k = 0;
    for (; k < r[3] && k < 15; k++)
        if (!(p.s[k] = char(c.sys->r8(r[2] + k)))) break;
    p.s[k] = 0;
}
bool display_text_in(vverb::Unit& u, int e, int slot, int v, char* out) {
    vv7::System& sys = u.sys;
    const uint32_t alg = sys.r32(kAlgorithm + 4 * uint32_t(e));
    if (alg >= 14 || slot < 0 || slot >= kAlgTables[alg].count) return false;
    const uint32_t va = kValues + 4 * uint32_t(e * 30 + slot);
    const uint32_t old_v = sys.r32(va), old_e = sys.r32(kEditEngine);
    sys.w32(va, uint32_t(v));
    sys.w32(kEditEngine, uint32_t(e));
    Caught c{&sys, sys.r32(kValueRowY + 4) + 1, 0, {}};
    const uint32_t a[4] = {0, 1, uint32_t(slot), 0};
    // Thumb code. A guard only: a call still running after 400 000 ARM steps (25 ms of unit time; the
    // drawing routines return within 1-75 us of host time) is abandoned and the readout made again later
    const bool ok = sys.call(kDrawValue[alg] | 1, a, kDrawText | 1, &catch_text, &c, 400000);
    sys.w32(va, old_v);
    sys.w32(kEditEngine, old_e);
    if (!ok || c.n == 0) return false;
    std::sort(c.part, c.part + c.n, [](const Caught::Part& x, const Caught::Part& y) { return x.x < y.x; });
    // the display's narrow space (`), degree sign (7f), percent sign (15) and infinity (10 11), as its
    // font draws them on the LCD; runs of spaces made one, ends trimmed
    int n = 0;
    for (int k = 0; k < c.n; k++)
        for (const char* q = c.part[k].s; *q && n < kTextLen - 3; q++) {
            const char ch = *q == '`' ? ' ' : *q;
            if (uint8_t(ch) == 0x7f) {
                out[n++] = char(0xC2), out[n++] = char(0xB0);
            } else if (uint8_t(ch) == 0x15) {
                out[n++] = '%';
            } else if (uint8_t(ch) == 0x10) {
                out[n++] = char(0xE2), out[n++] = char(0x88), out[n++] = char(0x9E);
            } else if (ch == ' ') {
                if (n > 0 && out[n - 1] != ' ') out[n++] = ' ';
            } else if (uint8_t(ch) >= 0x20 && uint8_t(ch) < 0x7f) {
                out[n++] = ch;
            }
        }
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = 0;
    // "- 5.0dB" -> "-5.0 dB": a sign joined to its number, a space between a number and its units
    char t[kTextLen + 1];
    int m = 0;
    for (int k = 0; k < n && m < kTextLen; k++) {
        const char ch = out[k];
        if (ch == ' ' && k > 0 && (out[k - 1] == '-' || out[k - 1] == '+') && k + 1 < n && std::isdigit(uint8_t(out[k + 1])))
            continue;
        t[m++] = ch;
        if ((std::isdigit(uint8_t(ch)) || uint8_t(ch) == 0x9E) && k + 1 < n && std::isalpha(uint8_t(out[k + 1])) && m < kTextLen)
            t[m++] = ' ';
    }
    std::memcpy(out, t, size_t(m));
    out[m] = 0;
    return m > 0;
}

class VVerbMachine final : public kit::Machine {
public:
    bool boot(const std::vector<uint8_t>& flash, const std::string& state, std::string* err) {
        unit_ = std::make_unique<vverb::Unit>();
        if (!unit_->power_on(flash, true, err, kPowerOnQuietMs)) return false;
        jit_built_ = unit_->jit_active();
        for (int n = 1; n <= 200; n++) {
            names_[0][size_t(n)] = unit_->single_name(n);
            names_[1][size_t(n)] = unit_->combi_name(n);
        }
        // the combis' contents as the flash holds them: words 0 and 1 the memories for A and B
        // (1-200), word 10 the routing (the firmware's c0002e1c reads them; core/SOURCE.md)
        for (int n = 1; n <= 200; n++) {
            const size_t rec = 0x5c000 + size_t((n - 1) / 50) * 0x1000 + size_t((n - 1) % 50) * 0x50;
            auto word = [&](int i) {
                uint32_t v;
                std::memcpy(&v, &flash[rec + size_t(4 * i)], 4);
                return v;
            };
            combi_[size_t(n)] = {word(0), word(1), word(10)};
        }
        for (size_t i = 0; i < size_t(NumSettings); i++) setting_of_[size_t(kSettings[i].nrpn)] = int16_t(i);
        restore(state);
        read_seen();
        read_settings();
        format_settings(1 << 30, true);   // readouts as the display shows them from the start
        sent_.prog[0] = host_prog_[0] = int(seen_.single[0]);   // the host's first values load what differs from these
        sent_.prog[1] = host_prog_[1] = int(seen_.single[1]);
        sent_.combi = host_combi_ = 0;
        published_.store(seen_pack(seen_));
        return true;
    }

    // ---- the front panel: keys and encoders into the firmware's panel chain, from the audio
    // thread (keys through a queue with a minimum hold, detents through counters)
    void panel_key(int id, bool down) override {
        if (id >= kEncoderIds && id < kEncoderIds + 50) {
            const int i = (id - kEncoderIds) / 10, k = (id - kEncoderIds) % 10;
            if (k < 2) {
                if (down) detents_[size_t(i)].fetch_add(k ? 1 : -1, std::memory_order_relaxed);
                return;
            }
            if (k != 2 || kTap[i] < 0) return;
            id = kTap[i];
        }
        keys_.push(id, down);
    }
    kit::PanelState panel() const override {
        kit::PanelState s;
        s.valid = !failed_.load();
        s.leds.assign(NumLeds, 0);
        s.pixels.assign(128 * 64, 0);
        uint32_t word = 0;
        unit_->panel_view(s.pixels.data(), &word);
        for (int i = 0; i < NumLeds; i++) s.leds[size_t(i)] = (word >> kLedBit[i] & 1) ? 255 : 0;
        // memories chosen on the panel (or by a combi) go back to the host's parameters
        const bool taken = taken_.load(std::memory_order_acquire) == asked_;   // first: then what is published is at least as new
        const uint64_t p = published_.load(std::memory_order_acquire);
        const Seen seen = seen_unpack(p);
        const bool loading = (p >> 48 & 3) || !taken;
        // and each engine's settings as the firmware holds them (a memory's, or edited on the panel),
        // except those the host has asked for and the firmware has not yet taken
        if (!loading && v_.size() >= size_t(NumAll)) {
            std::vector<float> ad(size_t(NumAll), std::numeric_limits<float>::quiet_NaN());
            bool any = false;
            if (seen.single[0] >= 1 && seen.single[0] <= 200 && seen.single[1] >= 1 && seen.single[1] <= 200 &&
                (std::lround(v_[ProgA]) != long(seen.single[0]) || std::lround(v_[ProgB]) != long(seen.single[1]))) {
                ad[ProgA] = float(seen.single[0]);
                ad[ProgB] = float(seen.single[1]);
                any = true;
            }
            for (int e = 0; e < 2; e++)
                for (size_t i = 0; i < size_t(NumSettings); i++) {
                    const int f = fw_val_[e][i].load(std::memory_order_relaxed);
                    if (f < 0 || busy_pub_[e][i].load(std::memory_order_relaxed)) continue;
                    if (std::lround(v_[pidx(e, i)]) != long(f)) ad[pidx(e, i)] = float(f), any = true;
                }
            if (any) {
                bool same = offered_vec_.size() == ad.size();
                for (size_t i = 0; same && i < ad.size(); i++)
                    same = (std::isnan(ad[i]) && std::isnan(offered_vec_[i])) || ad[i] == offered_vec_[i];
                if (!same) offered_vec_ = ad, serial_++;
                s.adopt = std::move(ad);
            }
        }
        s.adopt_serial = serial_;
        offer_.report(s);
        return s;
    }

    void prepare(int host_rate, int max_block) override {
        const int fpb = unit_->frames_per_block();
        bridge_.setup(host_rate, max_block, unit_->rate_hz(), 1, 0.0, 2);
        const size_t cap = size_t(bridge_.max_internal() + 4 * fpb + 64);
        for (auto& f : in_fifo_) f.assign(cap, 0u);
        for (auto& f : out_fifo_) f.assign(cap, 0.0f);
        in_n_ = 0;
        out_n_ = size_t(fpb);   // a block's worth of silence first: a block needs its whole input
        // the block of silence ahead, and the DSP program's own path: a block's input comes out two
        // blocks later (32 frames at 96 kHz) [E: the kit's latency check, a dry path through memory 1]
        latency_ = bridge_.latency_exact() + double(fpb + kDspBlocks * fpb) * host_rate / unit_->rate_hz();
    }
    long latency() const override { return std::lround(latency_); }
    bool live_readouts() const override { return true; }   // a combi changes the memories and routing
    // kTailSeconds, or endless where the unit holds: FEEDB of a delay line at -100 % or +100 % (step 0
    // or 200), the chorus's feedback at its ends, and the phaser's resonance at its top (measured: no
    // decay in 400 s; at one step below, 25.2 s) [E: check_machine --ring].
    double tail_seconds() const override {
        constexpr double endless = std::numeric_limits<double>::infinity();
        auto fw = [&](int e, int nrpn) { return fw_val_[e][size_t(setting_index(nrpn))].load(std::memory_order_relaxed); };
        for (int e = 0; e < 2; e++) {
            for (int fb : {62, 70, 78, 106})
                if (fw(e, fb) == 0 || fw(e, fb) == 200) return endless;
            const size_t res = size_t(setting_index(89));
            if (alg_pub_[e].load(std::memory_order_relaxed) == 11 && fw(e, 89) >= 0 &&
                fw(e, 89) == top_pub_[e][res].load(std::memory_order_relaxed))
                return endless;
        }
        return kTailSeconds;
    }

    // The flash image's own memories and combis, by the names it stores (empty records left out).
    // A memory plays alone on engine A (input A, output A); a combi sets both engines and its routing,
    // heard from both outputs.
    std::vector<kit::Preset> presets() const override {
        std::vector<kit::Preset> out;
        for (int n = 1; n <= 200; n++) {
            const std::string& name = names_[0][size_t(n)];
            if (name.empty()) continue;
            out.push_back({std::to_string(n) + " " + name, {float(n), float(n), 0, float(InA), float(OutA)}});
        }
        for (int n = 1; n <= 200; n++) {
            const std::string& name = names_[1][size_t(n)];
            const CombiRec& r = combi_[size_t(n)];
            if (name.empty() || r.a < 1 || r.a > 200 || r.b < 1 || r.b > 200) continue;
            out.push_back({"Combi " + std::to_string(n) + " " + name,
                           {float(r.a), float(r.b), float(n), float(InAB), float(OutAB)}});
        }
        return out;
    }

    void set_params(const std::vector<float>& v) override {
        v_ = v;
        offer_.host_set(v);
        Want w;
        w.prog[0] = std::clamp(int(std::lround(v[ProgA])), 1, 200);
        w.prog[1] = std::clamp(int(std::lround(v[ProgB])), 1, 200);
        w.combi = std::clamp(int(std::lround(v[Combi])), 0, 200);
        // translated wherever the translator is built and the host gives it executable memory
        w.interpret = g_interpreted.load(std::memory_order_relaxed) || !jit_built_;
        // a setting the host moves is asked for; the first call only notes where the host stands
        // (a session's settings come back through state(), a memory's from the firmware)
        if (v.size() >= size_t(NumAll)) {
            for (int e = 0; e < 2; e++)
                for (size_t i = 0; i < size_t(NumSettings); i++) {
                    const int x = std::clamp(int(std::lround(v[pidx(e, i)])), 0, kSettings[i].max);
                    if (baseline_ && x != host_last_[e][i]) want_set_[e][i] = int16_t(x), want_gen_[e][i]++;
                    host_last_[e][i] = x;
                }
            baseline_ = true;
        }
        w.set = want_set_;
        w.gen = want_gen_;
        // a memory or combi the host moves is loaded; one the host only took from the firmware
        // (adopted()) or holds still is not, whatever the firmware has loaded since
        for (int e = 0; e < 2; e++)
            if (w.prog[e] != host_prog_[e]) host_prog_[e] = w.prog[e], prog_gen_[e]++;
        if (w.combi != host_combi_) host_combi_ = w.combi, combi_gen_++;
        w.prog_gen[0] = prog_gen_[0], w.prog_gen[1] = prog_gen_[1], w.combi_gen = combi_gen_;
        inputs_.store(int(std::lround(v[Inputs])), std::memory_order_relaxed);
        output_.store(int(std::lround(v[Output])), std::memory_order_relaxed);
        want_ = w;
        // Before the first block the control thread still owns the unit: the settings are sent and
        // the unit runs until the firmware has loaded them, so a session opens already set up. Once
        // audio runs, the audio thread sends them and the load is heard as the unit does it.
        int owner = Free;
        if (owner_.compare_exchange_strong(owner, Control, std::memory_order_acq_rel)) {
            send(w, true);
            published_.store(seen_pack(seen_));
            owner_.store(Free, std::memory_order_release);
        } else {
            w.serial = ++asked_;
            mail_.post(w);
        }
    }

    // the host took the firmware's values into its parameters (Host::adopt): they are where the
    // host now stands, not moves of its own to send
    void adopted(const std::vector<float>& v) override {
        if (v.size() < size_t(NumAll)) return;
        v_ = v;
        offer_.host_set(v);
        for (int e = 0; e < 2; e++)
            for (size_t i = 0; i < size_t(NumSettings); i++)
                host_last_[e][i] = std::clamp(int(std::lround(v[pidx(e, i)])), 0, kSettings[i].max);
        host_prog_[0] = std::clamp(int(std::lround(v[ProgA])), 1, 200);
        host_prog_[1] = std::clamp(int(std::lround(v[ProgB])), 1, 200);
        host_combi_ = std::clamp(int(std::lround(v[Combi])), 0, 200);
    }

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(size_t(NumAll), "");
        if (v_.size() < size_t(NumAll)) return o;
        for (int e = 0; e < 2; e++)
            for (size_t i = 0; i < size_t(NumSettings); i++)
                if (const int f = fw_val_[e][i].load(std::memory_order_relaxed); f >= 0)
                    if (!get_text(text_[e][i], f, o.param[pidx(e, i)]))
                        o.param[pidx(e, i)] = "\u2026";   // its display text not made yet: busy, not a step number in no unit
        const Seen s = seen_unpack(published_.load());
        auto mem = [&](uint32_t n) {
            char b[64];
            std::snprintf(b, sizeof b, "%u %s", n, n >= 1 && n <= 200 ? names_[0][n].c_str() : "?");
            return std::string(b);
        };
        o.param[ProgA] = mem(s.single[0]);
        o.param[ProgB] = mem(s.single[1]);
        const int c = want_.combi;
        if (c == 0) o.param[Combi] = "none";
        else if (names_[1][size_t(c)].empty()) o.param[Combi] = std::to_string(c) + " (empty)";
        else {
            char cb[96];
            const CombiRec& r = combi_[size_t(c)];
            std::snprintf(cb, sizeof cb, "A %u, B %u", r.a, r.b);   // its name is the list's; the memories it set
            o.param[Combi] = cb;
        }
        o.param[Inputs] = want_inputs() == InA ? "A" : "A and B";
        static const char* outs[] = {"A", "B", "A + B"};
        o.param[Output] = outs[std::clamp(want_output(), 0, 2)];
        char b[160];
        std::snprintf(b, sizeof b, "A %s   B %s   routing %u   %d Hz", mem(s.single[0]).c_str(), mem(s.single[1]).c_str(),
                      s.routing, unit_->rate_hz());
        o.panel = b;
        if (failed_.load()) o.status = std::string("The DSP emulation stopped: ") + fail_msg_.data();
        o.choices = choices();
        return o;
    }

    // what the editor offers (Readouts::choices): the memories and combis by name; each setting's
    // range cut to the running algorithm's maximum; the named settings as lists. Made again only
    // when something in it changes.
    std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices() const {
        uint64_t sig = 1469598103934665603ull;
        auto mix = [&](uint64_t x) { sig = (sig ^ x) * 1099511628211ull; };
        for (int e = 0; e < 2; e++) {
            for (int k = 0; k < kNamed; k++) mix(name_gen_[e][size_t(k)].load(std::memory_order_acquire));
            for (size_t i = 0; i < size_t(NumSettings); i++) mix(uint64_t(top_pub_[e][i].load(std::memory_order_relaxed) + 2));
        }
        if (choices_ && sig == choices_sig_) return choices_;
        auto c = std::make_shared<std::vector<kit::Readouts::Choice>>(size_t(NumAll));
        bool whole = true;
        for (int n = 1; n <= 200; n++) {
            const std::string name = std::to_string(n) + " " + names_[0][size_t(n)];
            (*c)[ProgA].names.push_back(name);
            (*c)[ProgB].names.push_back(name);
        }
        (*c)[Combi].names.push_back("none");
        for (int n = 1; n <= 200; n++)
            (*c)[Combi].names.push_back(std::to_string(n) + " " + (names_[1][size_t(n)].empty() ? std::string("(empty)") : names_[1][size_t(n)]));
        for (int e = 0; e < 2; e++) {
            for (size_t i = 0; i < size_t(NumSettings); i++) (*c)[pidx(e, i)].top = top_pub_[e][i].load(std::memory_order_relaxed);
            // low cut, high freq and high gain filter the early reflections' input on V-Verb (the
            // only algorithm with the reverb's own three), and the effect's input elsewhere
            if (top_pub_[e][size_t(setting_index(30))].load(std::memory_order_relaxed) >= 0)
                for (int nrpn : {10, 11, 12}) (*c)[pidx(e, size_t(setting_index(nrpn)))].section = "Early reflections";
            for (int k = 0; k < kNamed; k++) {
                const uint32_t g = name_gen_[e][size_t(k)].load(std::memory_order_acquire);
                const int count = name_count_[e][size_t(k)].load(std::memory_order_relaxed);
                if (g & 1) whole = false;
                if ((g & 1) || count <= 0) continue;
                std::vector<std::string> list(static_cast<size_t>(count));
                bool ok = true;
                for (int v = 0; v < count && ok; v++) ok = get_text(name_text_[e][size_t(k)][size_t(v)], v, list[size_t(v)]);
                if (!ok || name_gen_[e][size_t(k)].load(std::memory_order_acquire) != g) {
                    whole = false;
                    continue;
                }
                (*c)[pidx(e, size_t(setting_index(kNamedNrpn[k])))].names = std::move(list);
            }
        }
        choices_ = std::move(c);
        choices_sig_ = whole ? sig : 0;   // a list still being made: look again next time
        return choices_;
    }

    // Each engine's memory and its settings as the firmware holds them, so a session reopens with the
    // edits made on the host or the panel: "vv2 <memory A> <memory B> <nrpn>=<value> ... b<nrpn>=<value> ..."
    // ("vv1 <memory A> <nrpn>=<value> ...": engine A only).
    std::string state() const override {
        const Seen s = seen_unpack(published_.load(std::memory_order_acquire));
        std::string out = "vv2 " + std::to_string(s.single[0]) + " " + std::to_string(s.single[1]);
        for (int e = 0; e < 2; e++)
            for (size_t i = 0; i < size_t(NumSettings); i++)
                if (const int f = fw_val_[e][i].load(std::memory_order_relaxed); f >= 0)
                    out += std::string(e ? " b" : " ") + std::to_string(kSettings[i].nrpn) + "=" + std::to_string(f);
        return out;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        int owner = Free;
        if (!audio_ && !owner_.compare_exchange_strong(owner, Audio, std::memory_order_acq_rel)) {
            std::fill(out_l, out_l + n, 0.0f);   // the control thread is still loading the settings
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        if (!audio_) unit_->board.core.jit_compile = false;   // compiling allocates and takes milliseconds: never here (core/SOURCE.md)
        audio_ = true;
        Want w;
        const bool took = mail_.take(w);
        if (took) send(w, false);
        panel_in();
        bridge_.process(in, out_l, out_r, n, [this](const float* const* x, float* l, float* r, int count) { render(x, l, r, count); });
        apply_restore();
        settings_out();
        publish_settings();
        format_settings(kTextsPerBlock);
        published_.store(seen_pack(seen_) | uint64_t(loading_[0]) << 48 | uint64_t(loading_[1]) << 49, std::memory_order_release);
        if (took) taken_.store(w.serial, std::memory_order_release);   // after the loads it started are published
    }

private:
    // audio thread: queued keys (held at least kKeyHoldMs of unit time, so the firmware's debounce
    // sees them) and detents into the unit
    void panel_in() {
        vverb::Unit& u = *unit_;
        const uint64_t now = uint64_t(u.ms() * 1000.0);
        keys_.poll(now, uint64_t(kKeyHoldMs * 1000.0), [&](int bit, bool down) { u.key(bit, down); });
        for (size_t i = 0; i < detents_.size(); i++)
            if (const int n = detents_[i].exchange(0, std::memory_order_relaxed)) u.turn(int(i), n);
    }
    static constexpr int kDspBlocks = 2;   // the SHARC program's input-to-output delay in DSP blocks [E]
    static constexpr double kPowerOnQuietMs = 2000;   // the firmware's power-on loads come in two bursts 1.3 s apart (core/SOURCE.md)
    static constexpr double kLoadQuietMs = 500;   // a load's DSP writes pause 69 ms at most [E: check_machine 2b]
    static constexpr double kKeyHoldMs = 80;   // the firmware scans the keys every 8 ticks and wants 3 scans
    // a load's DSP writes end within kLoadWritesMs after it shows (1808 ms at most over every memory
    // and stored combi) and pause at most kLoadPauseMs inside it (69 ms) [E: check_machine 2b, VVERB_ALL_LOADS]
    static constexpr double kLoadWritesMs = 2000, kLoadPauseMs = 100;
    static constexpr double kLoadMs = 4000;    // a load by MIDI is done when the firmware holds it, or after this
    static constexpr int kTextsPerBlock = 4;   // display texts made per process() call (a memory load changes ~30)
    static constexpr double kTextAgainMs = 30;  // an engine's texts made once more this long after its values change
    static constexpr double kRefreshMs = 4;     // one text made again this often, round both engines
    enum { Free, Control, Audio };

    int want_inputs() const { return inputs_.load(std::memory_order_relaxed); }
    int want_output() const { return output_.load(std::memory_order_relaxed); }

    // Send what differs from what the firmware was last sent. A combi sets both engines and the
    // routing; leaving the combis (0) sends both engines' memories again. settle: run the unit here
    // until each load is done (the control thread, before audio starts).
    void send(const Want& w, bool settle) {
        if (w.interpret != sent_.interpret || settle) unit_->board.core.jit_run = !w.interpret;
        // a load is done when the firmware holds the memory (a combi: the record's two), or after
        // kLoadMs if it never does (a combi number with no record)
        auto load = [&](int engine, int number) {
            unit_->program(engine, number);
            for (int e = 0; e < 2; e++)
                if (engine == 2 || engine == e) {
                    loading_[e] = true, load_until_[e] = unit_->ms() + kLoadMs;
                    const CombiRec& r = combi_[size_t(std::clamp(number, 0, 200))];
                    load_target_[e] = engine < 2 ? uint32_t(number) : e ? r.b : r.a;
                }
            if (settle) {
                try {
                    unit_->settle(kLoadQuietMs, 10000);
                } catch (std::exception& e) {
                    fail(e.what());
                }
            }
        };
        // a load drops the edits not yet sent to its engine: they were for the memory it replaces
        auto drop_pending = [&](int engine) {
            for (int e = 0; e < 2; e++)
                if (engine == 2 || engine == e) sent_set_[size_t(e)] = cur_set_[size_t(e)];
        };
        if (w.combi_gen != taken_combi_gen_) {
            taken_combi_gen_ = w.combi_gen;
            taken_prog_gen_[0] = w.prog_gen[0], taken_prog_gen_[1] = w.prog_gen[1];
            drop_pending(2);
            if (w.combi > 0) load(2, w.combi);
            else load(0, w.prog[0]), load(1, w.prog[1]);
        } else {
            for (int e = 0; e < 2; e++)
                if (w.prog_gen[e] != taken_prog_gen_[e]) taken_prog_gen_[e] = w.prog_gen[e], drop_pending(e), load(e, w.prog[e]);
        }
        sent_ = w;
        for (int e = 0; e < 2; e++)
            for (size_t i = 0; i < size_t(NumSettings); i++)
                if (w.set[e][i] >= 0 && w.gen[e][i] != taken_gen_[e][i]) {   // a move not taken yet: sent, whatever was sent before
                    cur_set_[e][i] = w.set[e][i];
                    sent_set_[e][i] = -1;
                    taken_gen_[e][i] = w.gen[e][i];
                }
        read_seen();
        read_settings();
        if (settle) {
            loading_[0] = loading_[1] = false;
            // before audio: the session's settings, then the host's, sent and taken here
            apply_restore();
            for (int round = 0; round < 64 && settings_out(); round++) {
                try {
                    unit_->settle(50, 2000);
                } catch (std::exception& e) {
                    fail(e.what());
                    break;
                }
                read_seen();
                read_settings();
            }
            publish_settings();
            format_settings(1 << 30, true);
        }
    }

    // ---- each engine's settings by NRPN (unit owner) ----
    // Which firmware slot holds each setting in the engine's running algorithm, and the values there.
    void read_settings() {
        for (int e = 0; e < 2; e++) {
            const uint32_t alg = unit_->sys.r32(kAlgorithm + 4 * uint32_t(e));
            auto& slot = slot_[e];
            if (int(alg) != alg_[e]) {
                alg_[e] = int(alg);
                alg_pub_[e].store(int(alg), std::memory_order_relaxed);
                slot.fill(-1);
                fmt_val_[e].fill(-1);
                if (alg < 14) {
                    const AlgTable& t = kAlgTables[alg];
                    for (int s = 0; s < t.count; s++) {
                        const uint32_t d = t.desc + uint32_t(4 * t.stride * s);
                        const uint32_t nrpn = unit_->sys.r32(d + 4);
                        if (nrpn < uint32_t(kMaxNrpn) && setting_of_[nrpn] >= 0) {
                            slot[size_t(setting_of_[nrpn])] = int8_t(s);
                            slot_max_[e][size_t(setting_of_[nrpn])] = int16_t(unit_->sys.r32(d));
                        }
                    }
                }
                for (size_t i = 0; i < size_t(NumSettings); i++)
                    top_pub_[e][i].store(slot[i] < 0 ? int16_t(-1) : slot_max_[e][i], std::memory_order_relaxed);
                for (int k = 0; k < kNamed; k++) {   // the names are made again for this algorithm
                    auto& gen = name_gen_[e][size_t(k)];
                    if (!(gen.load(std::memory_order_relaxed) & 1)) gen.fetch_add(1, std::memory_order_acq_rel);
                    name_count_[e][size_t(k)].store(0, std::memory_order_relaxed);
                    const int i = setting_index(kNamedNrpn[k]);
                    name_next_[e][size_t(k)] = i >= 0 && slot[size_t(i)] >= 0 ? 0 : -1;
                    if (name_next_[e][size_t(k)] < 0) gen.fetch_add(1, std::memory_order_release);
                }
            }
            for (size_t i = 0; i < size_t(NumSettings); i++)
                fw_[e][i] = slot[i] < 0 ? int16_t(-1)
                                        : int16_t(unit_->sys.r32(kValues + 4 * uint32_t(e * 30 + slot[i])));
        }
    }

    // Send what the host asked for and the firmware does not hold, one NRPN per 4 ms of unit time
    // (12 bytes on the MIDI wire), never during a memory load. true while any are still to go.
    bool settings_out() {
        bool more = false;
        const double now = unit_->ms();
        for (int e = 0; e < 2; e++) {
            if (loading_[e]) {
                more = true;
                continue;
            }
            for (size_t i = 0; i < size_t(NumSettings); i++) {
                const int w = cur_set_[e][i];
                if (w < 0 || w == sent_set_[e][i]) continue;
                if (slot_[e][i] < 0) {   // not in this algorithm: nothing to set
                    sent_set_[e][i] = int16_t(w);
                    continue;
                }
                const int target = std::min(w, int(slot_max_[e][i]));
                if (fw_[e][i] == target) {
                    sent_set_[e][i] = int16_t(w);
                    continue;
                }
                if (now < next_nrpn_ms_) {
                    more = true;
                    continue;
                }
                const int n = kSettings[i].nrpn;
                const uint8_t st = uint8_t(0xB0 | unit_->midi_channel(e));
                const uint8_t m[12] = {st, 99, uint8_t(n >> 7), st, 98, uint8_t(n & 127),
                                       st, 6,  uint8_t(w >> 7), st, 38, uint8_t(w & 127)};
                if (!unit_->midi(m, sizeof m)) {
                    more = true;
                    continue;
                }
                sent_set_[e][i] = int16_t(w);
                busy_from_[e][i] = fw_[e][i];   // in flight until the firmware's value moves (core/SOURCE.md: a few ms to over a second)
                next_nrpn_ms_ = now + 4.0;
                more = true;   // until the firmware shows it
            }
        }
        return more;
    }

    bool format(int e, size_t i, int v, char* out) {
        return slot_[e][i] >= 0 && display_text(*unit_, e, slot_[e][i], v, out);
    }
    // published texts: a seqlock over atomic words, so readouts() never sees one half-written
    struct Text {
        std::atomic<uint32_t> seq{0};
        std::atomic<int32_t> value{-1};
        std::array<std::atomic<uint64_t>, 3> w{};
    };
    static void put_text(Text& t, int v, const char* s) {
        uint64_t w[3] = {};
        std::memcpy(w, s, std::min(std::strlen(s) + 1, sizeof w));
        t.seq.fetch_add(1, std::memory_order_acq_rel);
        t.value.store(v, std::memory_order_relaxed);
        for (int k = 0; k < 3; k++) t.w[size_t(k)].store(w[k], std::memory_order_relaxed);
        t.seq.fetch_add(1, std::memory_order_release);
    }
    static bool get_text(const Text& t, int v, std::string& out) {
        for (int tries = 0; tries < 4; tries++) {
            const uint32_t s0 = t.seq.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            const int got = t.value.load(std::memory_order_relaxed);
            uint64_t w[3];
            for (int k = 0; k < 3; k++) w[k] = t.w[size_t(k)].load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (t.seq.load(std::memory_order_relaxed) != s0) continue;
            if (got != v) return false;
            char b[sizeof w + 1];
            std::memcpy(b, w, sizeof w);
            b[sizeof w] = 0;
            out = b;
            return !out.empty();
        }
        return false;
    }
    // format what changed, at most `budget` texts this time (each is a short run of the ARM). A text
    // can depend on the engine's other settings (a decay time on the size) and on state the firmware
    // works out after it has taken a value (DECAY's text, about 1.5 ms later, and after a load), so
    // any change to an engine's values makes all of its texts again, then once more kTextAgainMs
    // later; and one text is made again every kRefreshMs, round the settings of both engines.
    // before_audio: the control thread, before the first block: the core may be run on to the end
    // of its instruction first (a few steps of its own running, early) so the texts can be made now
    void format_settings(int budget, bool before_audio = false) {
        if (before_audio)
            while (!vverb_settled()) unit_->sys.run(1);
        const double now = unit_->ms();
        for (int e = 0; e < 2; e++) {
            if (loading_[e] || texts_wait_[e]) continue;
            if (fw_[e] != text_of_[e]) {
                text_of_[e] = fw_[e], fmt_val_[e].fill(-1);
                again_at_[e] = now + kTextAgainMs;
            } else if (again_at_[e] > 0 && now >= again_at_[e]) {
                again_at_[e] = 0, fmt_val_[e].fill(-1);
            }
            for (size_t i = 0; i < size_t(NumSettings) && budget > 0; i++) {
                const int f = fw_[e][i];
                if (f < 0 || f == fmt_val_[e][i]) continue;
                char b[kTextLen + 1];
                budget--;
                if (!format(e, i, f, b)) {
                    if (!vverb_settled()) return;   // try again after the next block
                    std::snprintf(b, sizeof b, "%d", f);
                }
                put_text(text_[e][i], f, b);
                fmt_val_[e][i] = int16_t(f);
            }
            for (int k = 0; k < kNamed && budget > 0; k++) {   // the named settings' lists, one name per text
                int& v = name_next_[e][size_t(k)];
                if (v < 0) continue;
                const size_t i = size_t(setting_index(kNamedNrpn[k]));
                const int top = std::min(int(slot_max_[e][i]), kMaxNames - 1);
                char b[kTextLen + 1];
                budget--;
                if (!format(e, i, v, b)) {
                    if (!vverb_settled()) return;
                    std::snprintf(b, sizeof b, "%d", v);
                }
                put_text(name_text_[e][size_t(k)][size_t(v)], v, b);
                if (++v > top) {
                    name_count_[e][size_t(k)].store(top + 1, std::memory_order_relaxed);
                    name_gen_[e][size_t(k)].fetch_add(1, std::memory_order_release);
                    v = -1;
                }
            }
        }
        if (budget <= 0 || now < next_refresh_ms_) return;
        next_refresh_ms_ = now + kRefreshMs;
        for (int tries = 0; tries < 2 * NumSettings; tries++) {
            refresh_ = (refresh_ + 1) % (2 * NumSettings);
            const int e = refresh_ / NumSettings;
            const size_t i = size_t(refresh_ % NumSettings);
            const int f = fw_[e][i];
            if (loading_[e] || texts_wait_[e] || f < 0 || fmt_val_[e][i] != f) continue;   // those still to make are made above
            char b[kTextLen + 1];
            if (format(e, i, f, b)) put_text(text_[e][i], f, b);
            break;
        }
    }
    bool vverb_settled() { return vv_arm7_settled(unit_->sys.cpu()); }

    // what readouts(), panel() and state() see; busy: asked for and not yet in the firmware
    void publish_settings() {
        for (int e = 0; e < 2; e++)
            for (size_t i = 0; i < size_t(NumSettings); i++) {
                const bool pending = cur_set_[e][i] >= 0 && cur_set_[e][i] != sent_set_[e][i];
                if (busy_from_[e][i] != kNotBusy && fw_[e][i] != busy_from_[e][i]) busy_from_[e][i] = kNotBusy;   // taken (or a panel edit, or a load)
                const bool flying = busy_from_[e][i] != kNotBusy;
                busy_pub_[e][i].store(pending || flying || loading_[e], std::memory_order_relaxed);
                fw_val_[e][i].store(fw_[e][i], std::memory_order_relaxed);
            }
    }

    // A session's saved settings (state()), parsed at boot; each engine's are sent once it holds
    // that memory.
    void restore(const std::string& state) {
        const bool v2 = state.rfind("vv2 ", 0) == 0;
        if (!v2 && state.rfind("vv1 ", 0) != 0) return;
        const char* c = state.c_str() + 4;
        char* end = nullptr;
        restore_prog_[0] = int(std::strtol(c, &end, 10));
        c = end;
        if (v2) restore_prog_[1] = int(std::strtol(c, &end, 10)), c = end;
        while (*c == ' ') {
            const int e = c[1] == 'b' ? 1 : 0;
            const long n = std::strtol(c + 1 + e, &end, 10);
            if (*end != '=') break;
            const long v = std::strtol(end + 1, &end, 10);
            if (n >= 0 && n < kMaxNrpn && setting_of_[size_t(n)] >= 0) restore_[e].push_back({int(n), int(v)});
            c = end;
        }
        for (int e = 0; e < 2; e++)
            if (restore_[e].empty()) restore_prog_[e] = 0;
    }
    void apply_restore() {
        for (int e = 0; e < 2; e++) {
            if (restore_prog_[e] == 0 || loading_[e]) continue;
            if (seen_.single[e] == uint32_t(restore_prog_[e])) {
                for (auto& [n, v] : restore_[e]) {
                    const size_t i = size_t(setting_of_[size_t(n)]);
                    cur_set_[e][i] = int16_t(std::clamp(v, 0, kSettings[i].max));
                    sent_set_[e][i] = -1;
                }
            }
            restore_prog_[e] = 0;   // once: a different memory means the session's settings no longer apply
        }
    }

    // after each run of the unit: a load is done when the firmware holds what was sent
    void track_loads() {
        const double now = unit_->ms();
        if (!texts_primed_)   // where the unit stood when audio started (its loads already run, before_audio)
            texts_primed_ = true, writes_seen_ = unit_->link.write_cmds, texts_single_[0] = seen_.single[0], texts_single_[1] = seen_.single[1];
        if (unit_->link.write_cmds != writes_seen_) writes_seen_ = unit_->link.write_cmds, last_write_ms_ = now;
        for (int e = 0; e < 2; e++) {
            if (loading_[e] && ((load_target_[e] != 0 && seen_.single[e] == load_target_[e]) || now > load_until_[e]))
                loading_[e] = false;
            if (seen_.single[e] != texts_single_[e]) texts_single_[e] = seen_.single[e], texts_wait_[e] = true, texts_from_[e] = now;
            if (texts_wait_[e] && (now - last_write_ms_ >= kLoadPauseMs || now - texts_from_[e] >= kLoadWritesMs))
                texts_wait_[e] = false, fmt_val_[e].fill(-1);
        }
    }

    void read_seen() {
        seen_.single[0] = unit_->sys.r32(kSingleA);
        seen_.single[1] = unit_->sys.r32(kSingleB);
        seen_.routing = unit_->sys.r32(kRouting);
    }
    static uint64_t seen_pack(const Seen& s) {
        return uint64_t(s.single[0] & 0xFFFF) | uint64_t(s.single[1] & 0xFFFF) << 16 | uint64_t(s.routing & 0xFFFF) << 32;
    }
    static Seen seen_unpack(uint64_t p) {
        Seen s;
        s.single[0] = uint32_t(p & 0xFFFF);
        s.single[1] = uint32_t(p >> 16 & 0xFFFF);
        s.routing = uint32_t(p >> 32 & 0xFFFF);
        return s;
    }

    void fail(const char* what) {
        if (failed_.load()) return;
        std::snprintf(fail_msg_.data(), fail_msg_.size(), "%s", what);
        failed_.store(true);
    }

    // `count` frames at the unit's rate: inputs into the FIFO, a DSP block whenever a block's worth
    // is there, outputs from the FIFO (a block of silence ahead, so it never runs dry).
    void render(const float* const* x, float* l, float* r, int count) {
        vverb::Unit& u = *unit_;
        const int fpb = u.frames_per_block();
        const bool to_b = want_inputs() == InAB;
        const size_t cap = in_fifo_[0].size();
        for (int i = 0; i < count && in_n_ < cap; i++) {
            in_fifo_[0][in_n_] = to_word(x[0][i]);
            in_fifo_[1][in_n_] = to_word(x[1][i]);
            in_n_++;
        }
        size_t used = 0;
        while (in_n_ - used >= size_t(fpb)) {
            sh::Board& b = u.board;
            b.in_n = size_t(fpb);
            for (int i = 0; i < fpb; i++) {
                const uint32_t wl = in_fifo_[0][used + size_t(i)], wr = in_fifo_[1][used + size_t(i)];
                b.in_a[size_t(i)] = {wl, wr};
                b.in_b[size_t(i)] = to_b ? std::array<uint32_t, 2>{wl, wr} : std::array<uint32_t, 2>{0u, 0u};
            }
            b.in_pos = b.out_n = 0;
            used += size_t(fpb);
            if (!failed_.load(std::memory_order_relaxed)) {
                try {
                    u.run_block();
                } catch (std::exception& e) {
                    fail(e.what());
                }
            }
            const int out = want_output();
            const size_t got = failed_.load(std::memory_order_relaxed) ? size_t(fpb) : b.out_n;
            for (size_t i = 0; i < got && out_n_ < cap; i++) {
                float ol = 0, orr = 0;
                if (!failed_.load(std::memory_order_relaxed)) {
                    if (out != OutB) ol += from_word(b.out_a[i][0]), orr += from_word(b.out_a[i][1]);
                    if (out != OutA) ol += from_word(b.out_b[i][0]), orr += from_word(b.out_b[i][1]);
                }
                out_fifo_[0][out_n_] = ol;
                out_fifo_[1][out_n_] = orr;
                out_n_++;
            }
        }
        if (used) {
            for (auto& f : in_fifo_) std::copy(f.begin() + long(used), f.begin() + long(in_n_), f.begin());
            in_n_ -= used;
        }
        read_seen();
        track_loads();
        read_settings();
        const size_t give = std::min(size_t(count), out_n_);
        std::copy(out_fifo_[0].begin(), out_fifo_[0].begin() + long(give), l);
        std::copy(out_fifo_[1].begin(), out_fifo_[1].begin() + long(give), r);
        std::fill(l + give, l + count, 0.0f);
        std::fill(r + give, r + count, 0.0f);
        for (auto& f : out_fifo_) std::copy(f.begin() + long(give), f.begin() + long(out_n_), f.begin());
        out_n_ -= give;
    }

    // the firmware's current memories and routing (v1.2 RAM; core/SOURCE.md)
    static constexpr uint32_t kSingleA = 0xC0200680, kSingleB = 0xC0200684, kRouting = 0xC020081C;

    std::unique_ptr<vverb::Unit> unit_;
    bool jit_built_ = false;
    std::array<std::array<std::string, 201>, 2> names_;   // [single | combi][1..200]
    struct CombiRec {
        uint32_t a = 0, b = 0, routing = 0;
    };
    std::array<CombiRec, 201> combi_{};
    kit::RateBridge bridge_;
    double latency_ = 0;
    std::array<std::vector<uint32_t>, 2> in_fifo_;
    std::array<std::vector<float>, 2> out_fifo_;
    size_t in_n_ = 0, out_n_ = 0;
    std::vector<float> v_;
    Want want_, sent_;
    Seen seen_;
    kit::Mailbox<Want> mail_;
    std::atomic<int> owner_{Free};
    bool audio_ = false;
    std::atomic<int> inputs_{InAB}, output_{OutAB};
    std::atomic<uint64_t> published_{0};
    std::atomic<bool> failed_{false};
    kit::PanelKeyQueue<64> keys_;
    std::array<std::atomic<int>, 5> detents_{};
    bool loading_[2] = {false, false};
    // an engine that has just loaded a memory (by MIDI or on the panel): its texts wait until that
    // load's DSP writes have ended (no write for kLoadPauseMs, or kLoadWritesMs after the firmware
    // shows the memory, whichever comes first), since DECAY's text follows state the firmware works
    // out from the load's last writes [E: check_machine 9, memories 2-14 in turn]. A host or panel
    // edit, or the other engine, does not start it nor keep it past kLoadWritesMs [E: check_machine 9].
    bool texts_wait_[2] = {false, false};
    uint32_t texts_single_[2] = {0, 0};
    bool texts_primed_ = false;
    double texts_from_[2] = {0, 0}, last_write_ms_ = 0;
    uint64_t writes_seen_ = 0;
    double load_until_[2] = {0, 0};
    mutable kit::FirmwareOffer offer_;
    mutable std::vector<float> offered_vec_;
    // each engine's settings, [engine][setting]: control thread
    using PerSetting = std::array<int16_t, NumSettings>;
    std::array<PerSetting, 2> want_set_ = {filled(-1), filled(-1)};
    std::array<std::array<uint32_t, NumSettings>, 2> want_gen_{}, taken_gen_{};   // control side; unit owner side
    int host_prog_[2] = {1, 2}, host_combi_ = 0;              // control side: where the host stands
    uint32_t prog_gen_[2] = {0, 0}, combi_gen_ = 0;
    uint32_t taken_prog_gen_[2] = {0, 0}, taken_combi_gen_ = 0;   // unit owner side
    uint32_t load_target_[2] = {0, 0};
    std::array<std::array<int, NumSettings>, 2> host_last_{};
    bool baseline_ = false;
    // unit owner
    std::array<int16_t, kMaxNrpn> setting_of_ = filled<kMaxNrpn>(-1);
    std::array<std::array<int8_t, NumSettings>, 2> slot_{};
    static constexpr int16_t kNotBusy = -2;
    std::atomic<int> alg_pub_[2] = {-1, -1};   // each engine's algorithm, for tail_seconds()
    std::array<PerSetting, 2> slot_max_{}, busy_from_ = {filled(kNotBusy), filled(kNotBusy)};
    std::array<PerSetting, 2> fw_ = {filled(-1), filled(-1)}, cur_set_ = {filled(-1), filled(-1)},
                              sent_set_ = {filled(-1), filled(-1)};
    int alg_[2] = {-2, -2};
    double next_nrpn_ms_ = 0;
    int restore_prog_[2] = {0, 0};
    std::vector<std::pair<int, int>> restore_[2];
    // published
    std::array<std::array<std::atomic<int16_t>, NumSettings>, 2> fw_val_{};
    std::array<std::array<std::atomic<bool>, NumSettings>, 2> busy_pub_{};
    std::array<PerSetting, 2> fmt_val_ = {filled(-1), filled(-1)};   // unit owner: the value each text is for
    std::array<PerSetting, 2> text_of_ = {filled(-1), filled(-1)};   // the engine's values its texts were made from
    double again_at_[2] = {0, 0}, next_refresh_ms_ = 0;
    int refresh_ = 0;
    std::array<std::array<Text, NumSettings>, 2> text_{};
    // the named settings' lists (kNamedNrpn) for the running algorithm: made by the unit owner, a
    // generation odd while being made; and each setting's maximum in the running algorithm (-1: none)
    std::array<std::array<int, kNamed>, 2> name_next_{};
    std::array<std::array<std::atomic<uint32_t>, kNamed>, 2> name_gen_{};
    std::array<std::array<std::atomic<int>, kNamed>, 2> name_count_{};
    std::array<std::array<std::array<Text, kMaxNames>, kNamed>, 2> name_text_{};
    std::array<std::array<std::atomic<int16_t>, NumSettings>, 2> top_pub_{};
    mutable uint64_t choices_sig_ = 0;   // readouts(): what the list below was made from
    mutable std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices_;
    template <int N = NumSettings>
    static std::array<int16_t, N> filled(int16_t v) {
        std::array<int16_t, N> a;
        a.fill(v);
        return a;
    }
    mutable uint32_t serial_ = 0;
    uint32_t asked_ = 0;                 // control thread: the last request posted
    std::atomic<uint32_t> taken_{0};     // the last request the audio thread has sent
    std::array<char, 200> fail_msg_{};
};

// v1.2's program: the flash image's first 320 KB (the ARM code, its tables and the DSP's boot
// stream; above it the unit's own setup, combis and memories, which differ from unit to unit). The
// machine reads v1.2's RAM and calls its routines by address, so another version is refused.
constexpr size_t kProgramBytes = 0x50000;
constexpr const char* kProgramSha256 = "c828015f2e8eae3db9cd5cc35051e943abd3fe57339cecb69faa2e8ff2790902";

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
    const std::vector<uint8_t>& flash = roms.bytes(0);
    if (flash.size() < kProgramBytes || kit::Sha256::of(flash.data(), kProgramBytes) != kProgramSha256) {
        if (err) *err = "this flash image is not the REV2496's v1.2 firmware (its program differs); the V-Verb plugin runs v1.2 only";
        return nullptr;
    }
    auto m = std::make_unique<VVerbMachine>();
    if (!m->boot(roms.bytes(0), state, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon V-Verb";
    i.state_tag = "VVERBKIT";
    i.settings_name = "ReflecticonVVerb";
    i.rom_env = "VVERB_ROMPATH";
    i.inputs = 2;
    i.tail_seconds = kTailSeconds;
    using K = kit::Param;
    i.params = {
        {"progA", "Engine A memory", K::Int, 1, 200, 1, {}, ""},
        {"progB", "Engine B memory", K::Int, 1, 200, 2, {}, ""},
        {"combi", "Combi", K::Int, 0, 200, 0, {}, ""},
        {"inputs", "Inputs", K::Choice, 0, 1, InAB, {"A", "A and B"}, ""},
        {"output", "Output", K::Choice, 0, 2, OutAB, {"A", "B", "A + B"}, ""},
    };
    kit::group(i.params, "Memories", {{"progA", "Engine A"}, {"progB", "Engine B"}, {"combi", "Combi"}});
    // the memories and combis are the flash image's, under their stored names: lists, left out while
    // there is no image to name them (Param::listed)
    for (auto& p : i.params)
        if (p.id == "progA" || p.id == "progB" || p.id == "combi") p.listed = true;
    kit::group(i.params, "In / Out", {{"inputs", "Inputs"}, {"output", "Output"}});
    i.groups = {"Memories", "In / Out"};
    // engine A's keep their plain ids ("decay"), engine B's are prefixed ("bDecay")
    // a box's place for each setting: in table order, those under a sub-heading after the rest
    std::array<int, NumSettings> place{};
    {
        std::array<int, NumGroups> pos{};
        for (int pass = 0; pass < 2; pass++)
            for (int k = 0; k < NumSettings; k++)
                if ((kSettings[k].section[0] != 0) == (pass == 1)) place[size_t(k)] = pos[size_t(kSettings[k].group)]++;
    }
    for (int e = 0; e < 2; e++) {
        for (const Setting& st : kSettings) {
            std::string id = st.id;
            if (e) id = "b" + std::string(1, char(std::toupper(id[0]))) + id.substr(1);
            K p{id, std::string(e ? "B " : "A ") + st.name, K::Int, 0, float(st.max), 0, {}, ""};
            p.group = std::string(e ? "B: " : "A: ") + kGroupName[st.group];
            p.short_name = st.short_;
            p.group_pos = place[size_t(&st - kSettings)];
            p.section = st.section;
            p.no_default = true;   // each memory sets its own; the host's default (step 0) is only a placeholder
            std::string algs;
            for (const AlgMask& m : kAlgsOf)
                if (m.nrpn == st.nrpn)
                    for (int a = 0; a < 14; a++)
                        if (m.algs >> a & 1) algs += std::string(algs.empty() ? "" : ", ") + kAlgorithmName[a];
            p.help = std::string("Engine ") + (e ? "B" : "A") + "'s " + st.name + " (" + algs + "), sent to the firmware as NRPN " +
                     std::to_string(st.nrpn) + " on the engine's MIDI channel and read back from it. The value is the unit's own step "
                     "number; the readout is what its display shows for it. Blank when the running algorithm has none; a memory load or a panel edit sets it from "
                     "the firmware.";
            i.params.push_back(std::move(p));
        }
        for (const char* g : kGroupName) i.groups.push_back(std::string(e ? "B: " : "A: ") + g);
    }
    // Each engine has its own DRY and FX LEVEL, and both engines are heard at once in the parallel
    // routings and combis, so no one setting of the unit takes the sound from dry to wet: the kit's Mix
    // does that, after the unit, beside the inputs and output
    i.mix_group = "In / Out";
    i.hide_unused = true;   // only the settings the running algorithms have
    i.pages = {{"Engine A", "A: "}, {"Engine B", "B: "}};
    kit::describe(i.params, {
        {"progA",
         "The memory (1-200) engine A plays, chosen as the unit chooses it from MIDI. Its name is read from your flash image. Loading takes the unit about a second, muted, as on the hardware."},
        {"progB",
         "The memory (1-200) engine B plays."},
        {"combi",
         "A combi (1-200) sets both engines' memories and the routing between them, from your flash image. 0: none; going back to 0 loads the two memories above again (the routing stays as the combi left it)."},
        {"inputs",
         "Which of the DSP's two stereo inputs get the plugin's input: A only, or A and B (both engines hear it in the parallel routings)."},
        {"output",
         "Which of the DSP's two stereo outputs the plugin plays: A, B, or the two added together (outside the unit)."},
    });
    i.roms = {
        {"flash image (512 KB)", {524288}, {{"51dc201ea23a9467524285261b3563e46421d54b42b448b0860be8f753eee8e3", "v1.2"}}, {"rev2496", "2496"}},
    };
    i.panel = vverb_layout();
    i.about = "An emulation of a 2000s digital reverb running its own control firmware and DSP program. "
              "Bring your own v1.2 flash image. Not affiliated with or endorsed by the maker.";
    return i;
}

}  // namespace

bool display_text(vverb::Unit& u, int engine, int slot, int v, char* out) { return display_text_in(u, engine, slot, v, out); }
int display_slots(vverb::Unit& u, int engine) {
    const uint32_t alg = u.sys.r32(kAlgorithm + 4 * uint32_t(engine & 1));
    return alg < 14 ? kAlgTables[alg].count : 0;
}

int display_slot_nrpn(vverb::Unit& u, int engine, int slot) {
    const uint32_t alg = u.sys.r32(kAlgorithm + 4 * uint32_t(engine & 1));
    if (alg >= 14 || slot < 0 || slot >= kAlgTables[alg].count) return -1;
    return int(u.sys.r32(kAlgTables[alg].desc + uint32_t(4 * kAlgTables[alg].stride * slot) + 4));
}

int display_slot_max(vverb::Unit& u, int engine, int slot) {
    const uint32_t alg = u.sys.r32(kAlgorithm + 4 * uint32_t(engine & 1));
    if (alg >= 14 || slot < 0 || slot >= kAlgTables[alg].count) return -1;
    return int(u.sys.r32(kAlgTables[alg].desc + uint32_t(4 * kAlgTables[alg].stride * slot)));
}

void set_interpreted(bool on) { g_interpreted.store(on, std::memory_order_relaxed); }

bool setting_named(int nrpn) {
    for (int n : kNamedNrpn)
        if (n == nrpn) return true;
    return false;
}

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace vverbplug
