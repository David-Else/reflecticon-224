#include "dppro_machine.hpp"
#include "dppro_panel.hpp"
#include "../core/engine.hpp"
#include "../core/pages.hpp"
#include "../../shared/core/meter.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>

namespace dpproplug {
namespace {

using dppro::Engine;
using dppro::ModSlot;
using dppro::Pages;
using dppro::Shown;
using dppro::Wants;
constexpr int kEntries = dppro::kEntries, kMix = dppro::kMixEntries;
constexpr int kFirstPage = 24;   // a chip's parameters on its first page; the rest (18 algorithms have more) on a second
constexpr int kSourceOff = 12;   // source codes 12-15 all read "Off" on the Mod page: the list stops at the first
constexpr const char* kOwnValues = "the effect's own";   // Variation -1: the preset's own values (variation $FF)
constexpr int kRangeRaw = 20000; // Additive Range: 20 raw a percent (measured on the panel), shown to +-1000 %

// The parameters, in table order. Ids and order stay once released; anything new goes at the end.
enum P { Effect, Lfo1Rate, Lfo1Shape, Lfo1Phase, Lfo2Rate, Lfo2Shape, Lfo2Phase, Chip0 };
// per chip, from Chip0 + 100 * chip
enum C { Algo, Var, Knob, Mix0, Par0 = Mix0 + kMix, Tweak0 = Par0 + kEntries, Mod0 = Tweak0 + 8, kChipParams = Mod0 + 32 };
// per modulation slot, from Mod0 + 8 * slot
enum F { Src, SrcMin, SrcMax, Map, Dest, Method, DMin, DMax };
constexpr int NumParams = Chip0 + 2 * kChipParams;
static_assert(kChipParams == 100, "a chip's parameters");
constexpr int cp(int c, int k) { return Chip0 + c * kChipParams + k; }
constexpr int mp(int c, int s, int f) { return cp(c, Mod0 + 8 * s + f); }
constexpr int lfo_param(int l, int k) { return Lfo1Rate + 3 * l + k; }

// The effect menu: the 134 ROM effects, 2000-2127 then 3000-3005 (the user banks 0 and 1 are on the panel)
int effect_number(int k) { return k < 128 ? 2000 + k : 3000 + (k - 128); }
int effect_index(int n) {
    if (n >= 2000 && n <= 2127) return n - 2000;
    if (n >= 3000 && n <= 3005) return 128 + (n - 3000);
    return -1;
}
std::string num4(int n) {
    char b[12];
    std::snprintf(b, sizeof b, "%04d", n);
    return b;
}
std::string percent(int raw) {
    char b[24];
    if (raw % 20 == 0) std::snprintf(b, sizeof b, "%d%%", raw / 20);
    else std::snprintf(b, sizeof b, "%.1f%%", double(raw) / 20.0);
    return b;
}
int raw_of(const Pages::Entry& e, float x) { return e.lo + int(std::lround(std::clamp(x, 0.0f, 1.0f) * float(e.hi - e.lo))); }
float norm_of(const Pages::Entry& e, int raw) { return e.hi > e.lo ? std::clamp(float(raw - e.lo) / float(e.hi - e.lo), 0.0f, 1.0f) : 0.0f; }
int range_raw(float x) { return int(std::lround(std::clamp(x, 0.0f, 1.0f) * float(2 * kRangeRaw))) - kRangeRaw; }
float range_norm(int raw) { return std::clamp(float(raw + kRangeRaw) / float(2 * kRangeRaw), 0.0f, 1.0f); }
// an entry's raw value in the edit buffer: section base + its offset, a big-endian word if wide, signed if its range is
int read_raw(const uint8_t* ebuf, int base, const Pages::Entry& e) {
    const int o = base + e.offset;
    if (o < 0 || o + (e.wide ? 1 : 0) >= dppro::kEditLen) return e.lo;
    if (e.wide) return int(int16_t(uint16_t(ebuf[o] << 8 | ebuf[o + 1])));
    return e.lo < 0 ? int(int8_t(ebuf[o])) : int(ebuf[o]);
}
ModSlot slot_of(const uint8_t* ebuf, int c, int s) {
    const uint8_t* q = ebuf + dppro::kPresetMod[c] + 0xE + 8 * s;
    ModSlot m;
    m.source = q[0] & 15, m.map = q[0] >> 4, m.dest = q[1] & 0x7f, m.absolute = q[1] >> 7, m.src_min = q[2], m.src_max = q[3];
    m.dest_min = uint16_t(q[4] << 8 | q[5]), m.dest_max = uint16_t(q[6] << 8 | q[7]);
    return m;
}
char lcd_char(char ch) {
    const unsigned char u = static_cast<unsigned char>(ch);
    if (u == 0x7E) return '>';   // the LCD's arrows (character ROM A00)
    if (u == 0x7F) return '<';
    return u >= 0x20 && u < 0x7E ? ch : ' ';
}
std::string trim(const char* s, size_t n) {
    std::string t;
    for (size_t i = 0; i < n; i++) t += lcd_char(s[i]);
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t;
}

class DpproMachine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        // the 27C040 pair, interleaved: the high EPROM holds the even bytes
        const std::vector<uint8_t>&hi = roms.bytes(0), &lo = roms.bytes(1);
        std::vector<uint8_t> image(hi.size() + lo.size());
        for (size_t i = 0; i < hi.size() && i < lo.size(); i++) image[2 * i] = hi[i], image[2 * i + 1] = lo[i];
        with_state_ = !state.empty();
        if (!engine_.boot(image, state)) {
            *err = "the OS did not start (not the DP Pro 1.10 ROMs?)";
            return false;
        }
        pages_ = std::make_unique<Pages>();
        if (!pages_->build(engine_.unit())) {
            *err = "the OS's tables could not be read (not the DP Pro 1.10 ROMs?)";
            return false;
        }
        for (int k = 0; k < Pages::kEffects; k++) effect_names_.push_back(num4(effect_number(k)) + " " + pages_->effects[size_t(k)]);
        ram_.assign(size_t(dppro::kRam), 0);
        offer_vec_.assign(NumParams, std::nanf(""));
        for (int& x : offered_) x = kNone;
        refresh();
        return true;
    }

    void prepare(int host_rate, int max_block) override { engine_.prepare(host_rate, max_block); }
    long latency() const override { return engine_.latency(); }
    bool live_readouts() const override { return true; }
    // ThE BooMer (2040) holds a sub-bass limit cycle for good (research notes 2026-12-04-1541: Expert Reverb 2's loop
    // filters at near-unity gain in 24-bit fixed point, about -43 dBFS whatever the input; the ESP2 spec's arithmetic,
    // so probably the unit's too). The three Signal Generator effects sound with no input at all, as the DP/4's Lunar
    // Self-Gen does: 2089 TabLe RaDio at -28 dBFS, 2127 ToNe Generator! (a tone) at -33 dBFS, 2088 InStanT AntiQue's
    // noise at about -74 dBFS. An edited effect (the OS's mark, $2003F6) or one from the user banks can ring far
    // longer than any ROM effect. All of these count as endless. Every other ROM effect reports Info::tail_seconds;
    // the longest rings 10.1 s (2051 SpAtiaL DelaYs). The Multi-ChoRus presets and SloW TreMoLo are not counted: what
    // they leave after an input is the DC hold, wandering at -80 to -98 dBFS as their LFOs move it, with the sound
    // under it 66 dB or more under the input's loudest block within 3 s (research notes 2026-12-07-2245 §5).
    double tail_seconds() const override {
        const Shown p = engine_.panel();
        if (!p.valid) return -1.0;
        const int e = p.effect;
        const bool holds = e == 2040 || e == 2088 || e == 2089 || e == 2127;
        if (holds || p.edited || effect_index(p.effect) < 0) return std::numeric_limits<double>::infinity();
        return -1.0;
    }

    void set_params(const std::vector<float>& v) override {
        offer_.host_set(v);
        refresh();
        take_edits(v);
        // before audio starts, the driver runs here so the first block hears the setting (a session load, an offline
        // render); once audio runs, the audio thread's driver sends it
        if (!audio_started_.load(std::memory_order_acquire)) {
            int free = 0;
            if (owner_.compare_exchange_strong(free, 1, std::memory_order_acq_rel)) {
                if (!audio_started_.load(std::memory_order_acquire)) engine_.run_until_idle();
                owner_.store(0, std::memory_order_release);
            }
        }
    }
    void adopted(const std::vector<float>& values) override {
        if (!host_seen_.empty() && values.size() == host_seen_.size()) host_seen_ = values;
    }

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        o.label.assign(NumParams, "");
        const Shown p = engine_.panel();
        if (!p.valid) return o;
        refresh();
        o.panel = trim(p.lcd, 24) + "|" + trim(p.lcd + 24, 24);
        // the effect last recalled: a ROM effect by its menu name, a user one (banks 0 and 1, on the panel) by its
        // number and the edit buffer's name
        const int fx = effect_index(p.effect);
        o.param[Effect] = fx >= 0 ? effect_names_[size_t(fx)] : p.effect >= 0 ? num4(p.effect) + " " + pages_->effect_name() : " ";
        for (int l = 0; l < 2; l++) {
            const int rate = p.ebuf[dppro::kPresetLfo + 2 * l], ps = p.ebuf[dppro::kPresetLfo + 2 * l + 1];
            o.param[size_t(lfo_param(l, 0))] = name(pages_->lfo_rates, rate);
            o.param[size_t(lfo_param(l, 1))] = name(pages_->lfo_shapes, ps & 15);
            // the phase only for the tempo-synced rates (codes below $14), as the LFO page shows it
            if (rate < 0x14) o.param[size_t(lfo_param(l, 2))] = name(pages_->lfo_phases, ps >> 4);
        }
        for (int c = 0; c < 2; c++) {
            const View& v = view_[c];
            if (!v.ok) continue;
            o.param[size_t(cp(c, Algo))] = v.al->name;
            // $FF: the effect holds its own values (the OS's user variation), no variation of the ROM's: Variation -1
            o.param[size_t(cp(c, Var))] = v.var == 0xFF ? std::string(kOwnValues) : name(v.al->variations, v.var);
            o.param[size_t(cp(c, Knob))] = std::to_string(v.knob);
            o.label[size_t(cp(c, Knob))] = v.knob_name.empty() ? std::string("Tweak Knob ") + char('1' + c) : v.knob_name;
            for (int k = 0; k < kMix; k++)
                if (v.shown_mix[k]) {
                    o.param[size_t(cp(c, Mix0 + k))] = v.mix_text[k].empty() ? std::string(" ") : v.mix_text[k];
                    o.label[size_t(cp(c, Mix0 + k))] = v.mx->entries[size_t(k)].name;
                }
            for (int k = 0; k < kEntries; k++)
                if (v.shown_par[k]) {
                    o.param[size_t(cp(c, Par0 + k))] = v.par_text[k].empty() ? std::string(" ") : v.par_text[k];
                    o.label[size_t(cp(c, Par0 + k))] = v.al->entries[size_t(k)].name;
                }
            for (int k = 0; k < 8; k++)
                o.param[size_t(cp(c, Tweak0 + k))] = v.tweak[k] >= 0 ? v.al->entries[size_t(v.tweak[k])].name : std::string("Undefined");
            for (int s = 0; s < 4; s++) {
                const ModSlot& m = v.mod[s];
                o.param[size_t(mp(c, s, Src))] = name(pages_->sources, std::min<int>(m.source, kSourceOff));
                o.param[size_t(mp(c, s, SrcMin))] = std::to_string(m.src_min);
                o.param[size_t(mp(c, s, SrcMax))] = std::to_string(m.src_max);
                o.param[size_t(mp(c, s, Map))] = name(pages_->maps, m.map);
                o.param[size_t(mp(c, s, Dest))] = dest_name(v, m.dest);
                o.label[size_t(mp(c, s, Dest))] = "Destination";
                o.param[size_t(mp(c, s, Method))] = name(pages_->methods, m.absolute);
                // the destination's range: Min and Max in its own units with Absolute, Range (Max) with Additive;
                // none with no destination
                if (m.dest && m.absolute) {
                    o.param[size_t(mp(c, s, DMin))] = v.dmin_text[s].empty() ? std::string(" ") : v.dmin_text[s];
                    o.label[size_t(mp(c, s, DMin))] = "Dest Min";
                    o.param[size_t(mp(c, s, DMax))] = v.dmax_text[s].empty() ? std::string(" ") : v.dmax_text[s];
                    o.label[size_t(mp(c, s, DMax))] = "Dest Max";
                } else if (m.dest) {
                    o.param[size_t(mp(c, s, DMax))] = percent(int16_t(m.dest_max));
                    o.label[size_t(mp(c, s, DMax))] = "Range";
                }
            }
        }
        o.choices = choices();
        const std::string routing = p.ebuf[dppro::kPresetRouting] < pages_->routings.size()
                                        ? pages_->routings[p.ebuf[dppro::kPresetRouting]]
                                        : std::string("?");
        if (p.busy && loads_asked_) o.status = "loading...";
        else o.status = "Routing " + routing + (p.edited ? "; edited (Compare)" : "");
        return o;
    }

    // The menu: the 134 ROM effects by number and name.
    std::vector<kit::Preset> presets() const override {
        std::vector<kit::Preset> out;
        for (int k = 0; k < Pages::kEffects; k++) out.push_back({effect_names_[size_t(k)], {float(k)}});
        return out;
    }

    // The OS's RAM (the effect and its edits, the user banks, the System/MIDI settings), under the engine's
    // boot-counter rule (Engine::state).
    std::string state() const override { return engine_.state(); }

    void panel_key(int id, bool down) override {
        if (id == KeyMeterFunction) {   // the panel's own latching switch: each push flips it, the OS never sees it
            if (down) meter_output_.store(!meter_output_.load(std::memory_order_relaxed), std::memory_order_relaxed);
            return;
        }
        engine_.panel_key(id, down);
    }
    kit::PanelState panel() const override {
        kit::PanelState s;
        const Shown p = engine_.panel();
        if (!p.valid) return s;
        refresh();
        s.valid = true;
        const bool blink_on =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() %
                500 < 250;
        const uint32_t lit = (p.led_on & ~p.led_blink) | (blink_on ? p.led_blink : 0u);
        s.leds.assign(kLeds, 0);
        for (int i = 0; i < kOsLeds; i++) s.leds[size_t(i)] = (lit >> i & 1) ? 255 : 0;
        // the Headroom meter: every meter is read on every look, so the one Meter Function switches to shows its own
        // recent level rather than a peak saved up while it was not shown
        const bool output = meter_output_.load(std::memory_order_relaxed);
        for (int c = 0; c < 2; c++) {
            const float in_db = meter_in_[c].level_db(), out_db = meter_out_[c].level_db(), db = output ? out_db : in_db;
            for (int k = 0; k < 6; k++) s.leds[size_t((c ? LedHeadroomR : LedHeadroomL) + k)] = db >= kHeadroomDb[k] ? 255 : 0;
        }
        s.leds[LedMeterFunction] = !output || blink_on ? 255 : 0;   // steady: the analog input; blinking: the digital output
        s.digits.assign(p.digits, p.digits + kDigits);
        s.alpha.resize(size_t(kLcd));
        for (int i = 0; i < kLcd; i++) s.alpha[size_t(i)] = lcd_char(p.lcd[i]);
        s.pixels.resize(size_t(kLcdDotsW) * size_t(kLcdDotsH));
        lcd_dots(p.lcd, s.pixels.data());   // the glass as the hardware panel draws it
        if (adopt_serial_) {
            s.adopt = offer_vec_;
            s.adopt_serial = adopt_serial_;
        }
        offer_.report(s);   // withdrawn if the host has moved what was offered
        return s;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        // the Headroom meter's input side first: in and out may alias
        meter_in_[0].note(in[0], n);
        meter_in_[1].note(in[1] ? in[1] : in[0], n);
        int free = 0;
        if (!owner_.compare_exchange_strong(free, 2, std::memory_order_acq_rel)) {   // the control side is loading
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        audio_started_.store(true, std::memory_order_release);
        engine_.process(in, out_l, out_r, n);
        owner_.store(0, std::memory_order_release);
        meter_out_[0].note(out_l, n);
        meter_out_[1].note(out_r, n);
    }

private:
    // What a chip runs, read from the edit buffer and drawn by the OS's own pages (core/pages.hpp).
    struct View {
        bool ok = false;
        int algo = -1, var = 0, routing = 0, knob = 0;
        uint32_t gen = 0;                                  // the engine's load generation the view was read at
        const Pages::Algorithm* al = nullptr;              // its algorithm's entries
        const Pages::Algorithm* mx = nullptr;              // its mixer's under the routing
        const std::vector<Pages::Dest>* dests = nullptr;   // its modulation destinations
        bool shown_mix[kMix] = {}, shown_par[kEntries] = {};
        int mix[kMix] = {}, par[kEntries] = {};
        int tweak[8] = {};                                 // Set Tweak: descriptor entry, -1 Undefined
        ModSlot mod[4];
        std::string knob_name, mix_text[kMix], par_text[kEntries], dmin_text[4], dmax_text[4];
    };
    static std::string name(const std::vector<std::string>& names, int i) {
        return i >= 0 && i < int(names.size()) && !names[size_t(i)].empty() ? names[size_t(i)] : std::to_string(i);
    }
    // a destination code's entry: 1-8 the mixer's entry code - 1 (section 0), 20 + n the algorithm's entry n (1)
    static const Pages::Entry* dest_entry(const View& v, int code, int* section, int* k) {
        if (code >= 1 && code <= kMix && code - 1 < int(v.mx->entries.size())) {
            *section = 0, *k = code - 1;
            return &v.mx->entries[size_t(code - 1)];
        }
        if (code >= 20 && code - 20 < int(v.al->entries.size())) {
            *section = 1, *k = code - 20;
            return &v.al->entries[size_t(code - 20)];
        }
        return nullptr;
    }
    static std::string dest_name(const View& v, int code) {
        for (const auto& d : *v.dests)
            if (d.code == code) return d.name;
        return "code " + std::to_string(code);
    }
    // the listed destination code nearest a host value (Dest is a slot over 0-127)
    static int dest_code(const View& v, float x) {
        const int want = int(std::lround(std::clamp(x, 0.0f, 1.0f) * 127.0f));
        int best = 0, dist = 1000;
        for (const auto& d : *v.dests)
            if (std::abs(d.code - want) < dist) dist = std::abs(d.code - want), best = d.code;
        return best;
    }

    // ---- control thread: the engine's edit buffer, read into the views ----
    // A chip's view is read again when its part of the edit buffer (or the routing) changes, and for a second after
    // panel keys (a tempo from Tap changes texts, not the buffer). While the engine is busy (a load or the host's
    // edits on their way) the views stay; once it is idle, they stand for what the OS holds, and their generations
    // follow the engine's.
    void refresh() const {
        if (!pages_) return;
        const Shown p = engine_.panel();
        if (!p.valid) return;
        const uint32_t serial = engine_.ram_serial();
        if (p.keys != keys_seen_) keys_seen_ = p.keys, keys_serial_ = serial;
        if (!p.busy) {
            bool want[2] = {!view_[0].ok && !read_once_, !view_[1].ok && !read_once_};
            static const int lo[2] = {dppro::kPresetMixer[0], dppro::kPresetMixer[1]};
            static const int hi[2] = {dppro::kPresetMixer[1], dppro::kPresetMod[1] + 0x2E};
            for (int c = 0; c < 2; c++) {
                const int ids = dppro::kPresetIds[c];
                want[c] = want[c] || std::memcmp(p.ebuf + lo[c], ebuf_seen_ + lo[c], size_t(hi[c] - lo[c])) != 0 ||
                          std::memcmp(p.ebuf + ids, ebuf_seen_ + ids, 3) != 0 ||
                          p.ebuf[dppro::kPresetRouting] != ebuf_seen_[dppro::kPresetRouting] ||
                          (serial != ram_seen_ && serial - keys_serial_ <= 4);
            }
            if (want[0] || want[1]) {
                if (serial != ram_seen_) engine_.ram(ram_.data()), ram_seen_ = serial;
                pages_->load(ram_.data(), p.ebuf);
                for (int c = 0; c < 2; c++)
                    if (want[c]) read_chip(c, p);
                read_once_ = true;
            }
            std::memcpy(ebuf_seen_, p.ebuf, sizeof ebuf_seen_);
            for (int c = 0; c < 2; c++) view_[c].gen = p.gen[c];
            fx_gen_ = p.fx_gen;
            // the OS holds what was sent: further moves are told from what it holds
            for (int c = 0; c < 2; c++) {
                const View& v = view_[c];
                for (int k = 0; k < kMix; k++) posted_[c][Mix0 + k] = v.mix[k];
                for (int k = 0; k < kEntries; k++) posted_[c][Par0 + k] = v.par[k];
                for (int s = 0; s < 4; s++) posted_mod_[c][s] = v.mod[s];
            }
            for (int l = 0; l < 2; l++) {
                posted_lfo_[l][0] = p.ebuf[dppro::kPresetLfo + 2 * l];
                posted_lfo_[l][1] = p.ebuf[dppro::kPresetLfo + 2 * l + 1] & 15;
                posted_lfo_[l][2] = p.ebuf[dppro::kPresetLfo + 2 * l + 1] >> 4;
            }
            loads_asked_ = false;
        }
        offer(p);
    }
    void read_chip(int c, const Shown& p) const {
        View& v = view_[c];
        const uint8_t* eb = p.ebuf;
        const int ids = dppro::kPresetIds[c];
        v.routing = eb[dppro::kPresetRouting] % Pages::kRoutings;
        v.var = eb[ids + 2];
        v.algo = pages_->find(eb[ids], eb[ids + 1]);
        v.ok = v.algo >= 0;
        if (!v.ok) return;
        v.al = &pages_->algorithm(v.algo);
        v.mx = &pages_->mixer(c, v.routing);
        v.dests = &pages_->dests(c, v.algo, v.routing);   // drawn on the booted RAM, not the loaded copy
        const int nm = std::min<int>(kMix, int(v.mx->entries.size())), n = std::min<int>(kEntries, int(v.al->entries.size()));
        const std::vector<bool> sm = pages_->shown(c, 0, nm), sp = pages_->shown(c, 1, n);
        for (int k = 0; k < kMix; k++) {
            const bool have = k < nm && v.mx->entries[size_t(k)].kind != 0;
            v.shown_mix[k] = have && sm[size_t(k)];
            v.mix[k] = have ? read_raw(eb, dppro::kPresetMixer[c], v.mx->entries[size_t(k)]) : 0;
            v.mix_text[k] = v.shown_mix[k] ? pages_->value_text(c, 0, k) : std::string();
        }
        for (int k = 0; k < kEntries; k++) {
            const bool have = k < n && v.al->entries[size_t(k)].kind != 0;
            v.shown_par[k] = have && sp[size_t(k)];
            v.par[k] = have ? read_raw(eb, dppro::kPresetAlgo[c], v.al->entries[size_t(k)]) : 0;
            v.par_text[k] = v.shown_par[k] ? pages_->value_text(c, 1, k) : std::string();
        }
        // Set Tweak holds parameter numbers (entry byte +5), $FF for Undefined
        for (int k = 0; k < 8; k++) {
            const int b = eb[dppro::kPresetTweak[c] + k];
            v.tweak[k] = -1;
            for (int j = 0; j < n && b != 0xFF; j++)
                if (v.al->entries[size_t(j)].number == b) {
                    v.tweak[k] = j;
                    break;
                }
        }
        v.knob = eb[dppro::kPresetMod[c]];
        v.knob_name = pages_->knob_name(c);
        // the Mod page prints a destination's Min/Max from a cache only its screen's entry fills (core/pages.hpp), so
        // with Absolute they are the destination's own Params drawing of the raw value
        for (int s = 0; s < 4; s++) {
            v.mod[s] = slot_of(eb, c, s);
            v.dmin_text[s].clear(), v.dmax_text[s].clear();
            int section = 0, k = 0;
            const Pages::Entry* e = v.mod[s].absolute ? dest_entry(v, v.mod[s].dest, &section, &k) : nullptr;
            if (!e) continue;
            const int a = std::clamp<int>(int16_t(v.mod[s].dest_min), e->lo, e->hi), b = std::clamp<int>(int16_t(v.mod[s].dest_max), e->lo, e->hi);
            v.dmin_text[s] = pages_->text_for(c, section, *e, k, a);
            v.dmax_text[s] = pages_->text_for(c, section, *e, k, b);
        }
    }

    // The menus (Readouts::choices). The same pointer until what they list changes: the editor rebuilds them only then.
    std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices() const {
        std::array<int, 2 * (3 + 8)> key{};
        for (int c = 0; c < 2; c++) {
            const View& v = view_[c];
            int* q = key.data() + 11 * c;
            q[0] = v.ok ? v.algo : -1, q[1] = v.routing, q[2] = v.ok ? int(v.dests->size()) : 0;
            for (int s = 0; s < 4; s++) q[3 + 2 * s] = v.mod[s].dest, q[4 + 2 * s] = v.mod[s].absolute;
        }
        if (choices_ && key == choices_key_) return choices_;
        auto out = std::make_shared<std::vector<kit::Readouts::Choice>>(size_t(NumParams));
        auto& ch = *out;
        ch[Effect].names = effect_names_;
        for (int l = 0; l < 2; l++) {
            ch[size_t(lfo_param(l, 0))].names = pages_->lfo_rates;
            ch[size_t(lfo_param(l, 1))].names = pages_->lfo_shapes;
            ch[size_t(lfo_param(l, 2))].names = pages_->lfo_phases;
        }
        std::vector<std::string> algos;
        for (int d = 0; d < Pages::kAlgorithms; d++) algos.push_back(pages_->algorithm(d).name);
        std::vector<std::string> sources(pages_->sources.begin(), pages_->sources.begin() + std::min<size_t>(pages_->sources.size(), kSourceOff + 1));
        for (int c = 0; c < 2; c++) {
            const View& v = view_[c];
            ch[size_t(cp(c, Algo))].names = algos;
            if (!v.ok) continue;
            auto& var = ch[size_t(cp(c, Var))];
            var.names = {kOwnValues};
            var.names.insert(var.names.end(), v.al->variations.begin(), v.al->variations.end());
            var.top = std::max(0, int(v.al->variations.size()) - 1);
            // a list entry: its texts, each at the slot value of its raw
            auto list = [&](kit::Readouts::Choice& x, const Pages::Entry& e) {
                if (e.kind != 3) return;
                for (int r = e.lo; r <= e.hi && r - e.lo < int(e.texts.size()); r++) {
                    x.names.push_back(e.texts[size_t(r - e.lo)]);
                    x.values.push_back(norm_of(e, r));
                }
            };
            for (int k = 0; k < kMix && k < int(v.mx->entries.size()); k++) list(ch[size_t(cp(c, Mix0 + k))], v.mx->entries[size_t(k)]);
            for (int k = 0; k < kEntries && k < int(v.al->entries.size()); k++) list(ch[size_t(cp(c, Par0 + k))], v.al->entries[size_t(k)]);
            std::vector<std::string> tweak{"Undefined"};
            for (const auto& e : v.al->entries) tweak.push_back(e.name);
            for (int k = 0; k < 8; k++) {
                ch[size_t(cp(c, Tweak0 + k))].names = tweak;
                ch[size_t(cp(c, Tweak0 + k))].top = int(v.al->entries.size()) - 1;
            }
            for (int s = 0; s < 4; s++) {
                ch[size_t(mp(c, s, Src))].names = sources;
                ch[size_t(mp(c, s, Map))].names = pages_->maps;
                ch[size_t(mp(c, s, Method))].names = pages_->methods;
                auto& d = ch[size_t(mp(c, s, Dest))];
                for (const auto& x : *v.dests) d.names.push_back(x.name), d.values.push_back(float(x.code) / 127.0f);
                int section = 0, k = 0;
                const Pages::Entry* e = v.mod[s].absolute ? dest_entry(v, v.mod[s].dest, &section, &k) : nullptr;
                if (e) list(ch[size_t(mp(c, s, DMin))], *e), list(ch[size_t(mp(c, s, DMax))], *e);
            }
        }
        choices_ = std::move(out);
        choices_key_ = key;
        return choices_;
    }

    // ---- what the OS holds and the host does not: offered for the host to adopt (PanelState::adopt) ----
    // Worked out on every call while the engine is idle; withdrawn while it is busy (nothing then stands for what the
    // OS will hold next). An entry goes when the host moves that parameter, or with a newer value.
    void offer(const Shown& p) const {
        if (host_seen_.empty()) return;
        if (p.busy) {
            withdraw();
            return;
        }
        bool any = false;
        auto put = [&](int i, float x, int osv) {
            offer_vec_[size_t(i)] = x;
            hist_[i][hist_n_[i]++ % kHist] = x;
            offered_[i] = osv;
            any = true;
        };
        auto offer_int = [&](int i, int osv) {
            if (int(std::lround(believed(i))) == osv || offered_[i] == osv) return;
            put(i, float(osv), osv);
        };
        auto offer_raw = [&](int i, const Pages::Entry& e, int raw) {
            if (raw_of(e, believed(i)) == raw || offered_[i] == raw) return;
            put(i, norm_of(e, raw), raw);
        };
        const int fx = effect_index(p.effect);
        if (fx >= 0) offer_int(Effect, fx);
        for (int l = 0; l < 2; l++)
            for (int k = 0; k < 3; k++) offer_int(lfo_param(l, k), posted_lfo_[l][k]);
        for (int c = 0; c < 2; c++) {
            const View& v = view_[c];
            if (!v.ok) continue;
            offer_int(cp(c, Algo), v.algo);
            offer_int(cp(c, Var), v.var == 0xFF ? -1 : v.var);
            offer_int(cp(c, Knob), v.knob);
            for (int k = 0; k < kMix; k++)
                if (v.shown_mix[k]) offer_raw(cp(c, Mix0 + k), v.mx->entries[size_t(k)], v.mix[k]);
            for (int k = 0; k < kEntries; k++)
                if (v.shown_par[k]) offer_raw(cp(c, Par0 + k), v.al->entries[size_t(k)], v.par[k]);
            for (int k = 0; k < 8; k++) offer_int(cp(c, Tweak0 + k), v.tweak[k]);
            for (int s = 0; s < 4; s++) {
                const ModSlot& m = v.mod[s];
                offer_int(mp(c, s, Src), std::min<int>(m.source, kSourceOff));
                offer_int(mp(c, s, SrcMin), m.src_min);
                offer_int(mp(c, s, SrcMax), m.src_max);
                offer_int(mp(c, s, Map), m.map);
                offer_int(mp(c, s, Method), m.absolute);
                const int di = mp(c, s, Dest);
                if (dest_code(v, believed(di)) != m.dest && offered_[di] != m.dest) put(di, float(m.dest) / 127.0f, m.dest);
                int section = 0, k = 0;
                const Pages::Entry* e = m.dest && m.absolute ? dest_entry(v, m.dest, &section, &k) : nullptr;
                if (e) {
                    offer_raw(mp(c, s, DMin), *e, int16_t(m.dest_min));
                    offer_raw(mp(c, s, DMax), *e, int16_t(m.dest_max));
                } else if (m.dest) {
                    const int i = mp(c, s, DMax), raw = int16_t(m.dest_max);
                    if (range_raw(believed(i)) != raw && offered_[i] != raw) put(i, range_norm(raw), raw);
                }
            }
        }
        if (any) adopt_serial_++;
    }
    void withdraw() const {
        for (int i = 0; i < NumParams; i++) offer_vec_[size_t(i)] = std::nanf(""), offered_[i] = kNone;
    }
    // what the host holds, as far as the machine can tell: the newest of its last value and what was offered
    float believed(int i) const {
        const float x = offer_vec_[size_t(i)];
        return std::isnan(x) ? host_seen_[size_t(i)] : x;
    }

    // ---- control thread: the host's moves to the OS ----
    // A parameter the host has moved since its last call (not to a value offered for it to adopt) is sent. A recall
    // in the same call goes alone (both chips then hold what it loads), as does a chip's algorithm or variation load
    // (that chip's other moves wait for what it loads).
    void take_edits(const std::vector<float>& v) {
        const bool first = host_seen_.empty();
        if (first) host_seen_ = v;
        auto changed = [&](int i) { return !first && std::fabs(v[size_t(i)] - host_seen_[size_t(i)]) >= 1e-6f; };
        auto moved = [&](int i) {
            if (!changed(i)) return false;
            for (int h = 0; h < std::min(hist_n_[i], kHist); h++)
                if (std::fabs(v[size_t(i)] - hist_[i][h]) < 1e-6f) return false;   // an adopted offer
            return true;
        };
        auto iv = [&](int i, int lo, int hi) { return std::clamp(int(std::lround(v[size_t(i)])), lo, hi); };
        for (int i = 0; i < NumParams; i++)
            if (moved(i)) offer_vec_[size_t(i)] = std::nanf(""), offered_[i] = kNone;
        bool sent = false;
        const Shown p = engine_.panel();
        // a new instance (no saved RAM) whose first values ask for another effect than the OS booted with recalls it;
        // with a saved RAM the OS's own effect and edits stand
        const bool recall = moved(Effect) || (first && !with_state_ && effect_number(iv(Effect, 0, Pages::kEffects - 1)) != p.effect);
        if (recall) {
            wants_.effect = effect_number(iv(Effect, 0, Pages::kEffects - 1));
            wants_.effect_serial++;
            sent = loads_asked_ = true;
        }
        for (int l = 0; l < 2 && !recall; l++) {
            if (!moved(lfo_param(l, 0)) && !moved(lfo_param(l, 1)) && !moved(lfo_param(l, 2))) continue;
            const int top[3] = {52, 7, 8};
            for (int k = 0; k < 3; k++)
                if (moved(lfo_param(l, k))) posted_lfo_[l][k] = iv(lfo_param(l, k), 0, top[k]);
            wants_.lfo_rate[l] = uint8_t(posted_lfo_[l][0]);
            wants_.lfo_shape[l] = uint8_t(posted_lfo_[l][1]);
            wants_.lfo_phase[l] = uint8_t(posted_lfo_[l][2]);
            wants_.lfo_serial[l]++;
            sent = true;
        }
        for (int c = 0; c < 2 && !recall; c++) {
            Wants::Chip& w = wants_.chip[c];
            const View& vw = view_[c];
            if (moved(cp(c, Algo))) {
                const Pages::Algorithm& a = pages_->algorithm(iv(cp(c, Algo), 0, Pages::kAlgorithms - 1));
                w.family = a.family, w.index = a.index;
                w.var = moved(cp(c, Var)) ? iv(cp(c, Var), 0, int(a.variations.size()) - 1) : 0;
                w.algo_serial++;
                sent = loads_asked_ = true;
                continue;
            }
            if (moved(cp(c, Var)) && vw.ok && v[size_t(cp(c, Var))] > -0.5f) {   // -1, the effect's own values, loads nothing
                w.var = iv(cp(c, Var), 0, std::max(0, int(vw.al->variations.size()) - 1));
                w.var_serial++;
                sent = loads_asked_ = true;
                continue;
            }
            if (!vw.ok) continue;
            if (moved(cp(c, Knob))) {
                w.knob = uint8_t(iv(cp(c, Knob), 0, 127));
                w.knob_serial++;
                sent = true;
            }
            for (int k = 0; k < kMix; k++) {
                const int i = cp(c, Mix0 + k);
                if (!moved(i) || !vw.shown_mix[k]) continue;
                const int raw = raw_of(vw.mx->entries[size_t(k)], v[size_t(i)]);
                if (raw == posted_[c][Mix0 + k]) continue;
                posted_[c][Mix0 + k] = raw;
                w.mix[k] = int16_t(raw);
                w.mix_serial[k]++;
                sent = true;
            }
            for (int k = 0; k < kEntries; k++) {
                const int i = cp(c, Par0 + k);
                if (!moved(i) || !vw.shown_par[k]) continue;
                const int raw = raw_of(vw.al->entries[size_t(k)], v[size_t(i)]);
                if (raw == posted_[c][Par0 + k]) continue;
                posted_[c][Par0 + k] = raw;
                w.param[k] = int16_t(raw);
                w.param_serial[k]++;
                sent = true;
            }
            for (int k = 0; k < 8; k++)
                if (moved(cp(c, Tweak0 + k))) {
                    w.tweak[k] = int8_t(iv(cp(c, Tweak0 + k), -1, int(vw.al->entries.size()) - 1));
                    w.tweak_serial[k]++;
                    sent = true;
                }
            for (int s = 0; s < 4; s++) {
                bool any = false;
                for (int f = 0; f < 8; f++) any = any || moved(mp(c, s, f));
                if (!any) continue;
                ModSlot m = posted_mod_[c][s];
                if (moved(mp(c, s, Src))) m.source = uint8_t(iv(mp(c, s, Src), 0, kSourceOff));
                if (moved(mp(c, s, SrcMin))) m.src_min = uint8_t(iv(mp(c, s, SrcMin), 0, 127));
                if (moved(mp(c, s, SrcMax))) m.src_max = uint8_t(iv(mp(c, s, SrcMax), 0, 127));
                if (moved(mp(c, s, Map))) m.map = uint8_t(iv(mp(c, s, Map), 0, 9));
                if (moved(mp(c, s, Method))) m.absolute = uint8_t(iv(mp(c, s, Method), 0, 1));
                if (moved(mp(c, s, Dest))) m.dest = uint8_t(dest_code(vw, v[size_t(mp(c, s, Dest))]));
                // the range in the destination's units (Absolute), or the Range (Additive): from the host's values over
                // the destination now, when they or what they mean (the destination, the method) moved
                const bool remap = moved(mp(c, s, Dest)) || moved(mp(c, s, Method));
                int section = 0, k = 0;
                const Pages::Entry* e = m.dest && m.absolute ? dest_entry(vw, m.dest, &section, &k) : nullptr;
                if (e) {
                    if (remap || moved(mp(c, s, DMin))) m.dest_min = uint16_t(raw_of(*e, v[size_t(mp(c, s, DMin))]));
                    if (remap || moved(mp(c, s, DMax))) m.dest_max = uint16_t(raw_of(*e, v[size_t(mp(c, s, DMax))]));
                } else if (m.dest && (remap || moved(mp(c, s, DMax)))) {
                    m.dest_max = uint16_t(range_raw(v[size_t(mp(c, s, DMax))]));
                }
                if (m == posted_mod_[c][s]) continue;
                posted_mod_[c][s] = m;
                w.mod[s] = m;
                w.mod_serial[s]++;
                sent = true;
            }
        }
        // from here, what the host may adopt is what stands on offer now and what is offered later
        for (int i = 0; i < NumParams; i++) {
            hist_n_[i] = 0;
            if (!std::isnan(offer_vec_[size_t(i)])) hist_[i][hist_n_[i]++] = offer_vec_[size_t(i)];
        }
        host_seen_ = v;
        if (sent) {
            for (int c = 0; c < 2; c++) wants_.chip[c].gen = view_[c].gen;
            wants_.fx_gen = fx_gen_;
            engine_.set_wants(wants_);
        }
        if (first) offer(engine_.panel());   // what the OS holds against the host's first values
    }

    static constexpr int kHist = 4;
    static constexpr int kNone = std::numeric_limits<int>::min();
    Engine engine_;
    std::atomic<int> owner_{0};   // 0 free, 1 control (running the driver before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    // the panel's Headroom meter (dppro_panel.hpp): the input the converters get and the output they send, per channel
    kit::PeakMeter meter_in_[2], meter_out_[2];
    std::atomic<bool> meter_output_{false};   // Meter Function pushed in: the output (out, as after power-up: the input)
    bool with_state_ = false;
    std::unique_ptr<Pages> pages_;
    std::vector<std::string> effect_names_;
    // control thread
    Wants wants_;
    std::vector<float> host_seen_;
    mutable std::vector<uint8_t> ram_;
    mutable uint32_t ram_seen_ = ~0u, keys_seen_ = 0, keys_serial_ = 0, fx_gen_ = 0;
    mutable uint8_t ebuf_seen_[dppro::kEditLen] = {};
    mutable bool read_once_ = false, loads_asked_ = false;
    mutable View view_[2];
    mutable int posted_[2][kChipParams] = {};
    mutable ModSlot posted_mod_[2][4];
    mutable int posted_lfo_[2][3] = {};
    mutable std::array<int, 22> choices_key_{};
    mutable std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices_;
    mutable std::vector<float> offer_vec_;
    mutable int offered_[NumParams] = {};
    mutable float hist_[NumParams][kHist] = {};
    mutable int hist_n_[NumParams] = {};
    mutable uint32_t adopt_serial_ = 0;
    mutable kit::FirmwareOffer offer_;
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
    if (!roms.complete()) {
        *err = "ROMs missing";
        return nullptr;
    }
    auto m = std::make_unique<DpproMachine>();
    if (!m->boot(roms, state, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon DP Pro";
    i.state_tag = "DPPROKIT";
    i.settings_name = "ReflecticonDPPro";
    i.rom_env = "DPPRO_ROMPATH";
    i.inputs = 2;
    i.tail_seconds = 30;   // fixed (shared/README.md, Tails)
    using K = kit::Param;
    i.params = {
        {"effect", "Effect", K::Int, 0, float(Pages::kEffects - 1), 0, {}, ""},
        {"lfo1Rate", "LFO 1 Rate", K::Int, 0, 52, 0, {}, ""},
        {"lfo1Shape", "LFO 1 Shape", K::Int, 0, 7, 0, {}, ""},
        {"lfo1Phase", "LFO 1 Phase", K::Int, 0, 8, 0, {}, ""},
        {"lfo2Rate", "LFO 2 Rate", K::Int, 0, 52, 0, {}, ""},
        {"lfo2Shape", "LFO 2 Shape", K::Int, 0, 7, 0, {}, ""},
        {"lfo2Phase", "LFO 2 Phase", K::Int, 0, 8, 0, {}, ""},
    };
    static const char* const kField[8] = {"Src", "SrcMin", "SrcMax", "Map", "Dest", "Method", "DestMin", "DestMax"};
    static const char* const kFieldName[8] = {"Source", "Source Min", "Source Max", "Map", "Destination", "Method", "Dest Min",
                                              "Dest Max"};
    for (int c = 0; c < 2; c++) {
        const std::string X(1, char('A' + c)), esp = "ESP-" + X;
        i.params.push_back({"algo" + X, esp + " Algorithm", K::Int, 0, float(Pages::kAlgorithms - 1), 0, {}, ""});
        i.params.push_back({"var" + X, esp + " Variation", K::Int, -1, 63, 0, {}, ""});
        i.params.push_back({std::string("knob") + char('1' + c), std::string("Tweak Knob ") + char('1' + c), K::Int, 0, 127, 0, {}, ""});
        for (int k = 0; k < kMix; k++)
            i.params.push_back({"mix" + X + std::to_string(k + 1), esp + " Mixer " + std::to_string(k + 1), K::Float, 0, 1, 0, {}, ""});
        for (int k = 0; k < kEntries; k++) {
            char id[16];
            std::snprintf(id, sizeof id, "par%s%02d", X.c_str(), k + 1);
            i.params.push_back({id, esp + " Parameter " + std::to_string(k + 1), K::Float, 0, 1, 0, {}, ""});
        }
        for (int k = 0; k < 8; k++)
            i.params.push_back({"tweak" + X + std::to_string(k + 1), esp + " Set Tweak " + std::to_string(k + 1), K::Int, -1, 48, -1, {}, ""});
        for (int s = 0; s < 4; s++)
            for (int f = 0; f < 8; f++) {
                const std::string id = "mod" + X + std::to_string(s + 1) + kField[f];
                const std::string nm = esp + " Mod " + std::to_string(s + 1) + " " + kFieldName[f];
                const K::Kind kind = f == Dest || f == DMin || f == DMax ? K::Float : K::Int;
                const float hi = f == Src ? float(kSourceOff) : f == SrcMin || f == SrcMax ? 127.0f : f == Map ? 9.0f : 1.0f;
                const float def = f == Src ? float(kSourceOff) : f == SrcMax ? 127.0f : 0.0f;
                i.params.push_back({id, nm, kind, 0, hi, def, {}, ""});
            }
    }
    // the boxes (each page must fit 900 pt): "Effect" on every page (the effect, both Tweak knobs, the kit's Mix; with
    // no ROMs the Mix alone, beside the ROM button); "Tweak & LFOs" (the LFOs, both chips' Set Tweak slots); per chip one
    // page of its algorithm, variation and mixer over its first 24 parameters, one of the rest (only where the
    // algorithm has them: 18 of the 42 do), and one of its four modulation slots
    kit::group(i.params, "Effect", {{"effect", "Effect"}, {"knob1", "Tweak Knob 1"}, {"knob2", "Tweak Knob 2"}});
    kit::group(i.params, "E: LFOs",
               {{"lfo1Rate", "LFO 1 Rate"}, {"lfo1Shape", "LFO 1 Shape"}, {"lfo1Phase", "LFO 1 Phase"}, {"lfo2Rate", "LFO 2 Rate"},
                {"lfo2Shape", "LFO 2 Shape"}, {"lfo2Phase", "LFO 2 Phase"}});
    i.groups = {"Effect", "E: LFOs", "E: ESP-A Set Tweak", "E: ESP-B Set Tweak"};
    i.mix_group = "Effect";
    i.pages.push_back({"Tweak & LFOs", "E: "});
    for (int c = 0; c < 2; c++) {
        const std::string X(1, char('A' + c)), esp = "ESP-" + X;
        const std::string g_esp = X + ": " + esp, g_tw = "E: " + esp + " Set Tweak", g_par = X + ": Parameters",
                          g_par2 = X + "2: Parameters", g_mod = X + "M: Mod";   // + the slot, a box each: "Mod1", as the OS writes it ("Src1=")
        for (int k = 0; k < kChipParams; k++) {
            K& p = i.params[size_t(cp(c, k))];
            if (k == Knob) continue;
            if (k == Algo || k == Var || (k >= Mix0 && k < Par0)) {
                p.group = g_esp;
                p.short_name = k == Algo ? "Algorithm" : k == Var ? "Variation" : "Mixer " + std::to_string(k - Mix0 + 1);
                p.group_pos = k;
            } else if (k >= Par0 && k < Tweak0) {
                p.group = k - Par0 < kFirstPage ? g_par : g_par2;
                p.short_name = "Parameter " + std::to_string(k - Par0 + 1);
                p.group_pos = k;
            } else if (k >= Tweak0 && k < Mod0) {
                p.group = g_tw;
                p.short_name = X + std::to_string(k - Tweak0 + 1);
                p.group_pos = k;
            } else {
                const int s = (k - Mod0) / 8, f = (k - Mod0) % 8;
                p.group = g_mod + std::to_string(s + 1);
                p.short_name = kFieldName[f];
                p.group_pos = k;
            }
        }
        for (const auto& g : {g_esp, g_par, g_par2}) i.groups.push_back(g);
        for (int s = 0; s < 4; s++) i.groups.push_back(g_mod + std::to_string(s + 1));
        i.wide_groups.push_back(g_par), i.wide_groups.push_back(g_par2);
        i.pages.push_back({esp, X + ": "});
        i.pages.push_back({esp + " " + std::to_string(kFirstPage + 1) + "-49", X + "2: "});
        i.pages.push_back({esp + " Mod", X + "M: "});
    }
    // soft slots: named by what the chip runs (Readouts::label), hidden where it has no such entry
    for (int c = 0; c < 2; c++) {
        for (int k = Mix0; k < Tweak0; k++) i.params[size_t(cp(c, k))].soft = true;
        i.params[size_t(cp(c, Knob))].soft = true;
        for (int s = 0; s < 4; s++)
            for (int f : {Dest, DMin, DMax}) i.params[size_t(mp(c, s, f))].soft = true;
    }
    // names, never bare numbers: left out while the machine gives none
    for (auto& p : i.params)
        if (p.kind == K::Int && p.id != "knob1" && p.id != "knob2" && p.id.find("SrcM") == std::string::npos) p.listed = true;
    // what the loaded effect holds: no value is a fitting default
    for (auto& p : i.params)
        if (p.id != "effect") p.no_default = true;
    i.hide_unused = true;
    kit::describe(i.params, {
        {"effect",
         "The effect: one of the 134 in the unit's ROM (2000-2127 and 3000-3005), recalled as its Select Effect page "
         "recalls it (both chips, the routing, the LFOs). The unit's user banks (0 and 1) and saving are on the hardware "
         "panel; a user effect recalled there reads as its number and name."},
        {"lfo1Rate", "LFO 1's rate, as the Mod pages' LFO page sets it: beats and note values follow the unit's tempo (Tap), "
                     "the rest are in Hz. A modulation source for both chips."},
        {"lfo2Rate", "LFO 2's rate, as LFO 1's."},
        {"lfo1Shape", "LFO 1's wave shape."},
        {"lfo2Shape", "LFO 2's wave shape."},
        {"lfo1Phase", "LFO 1's phase, shown for the tempo-synced rates only (as on the LFO page)."},
        {"lfo2Phase", "LFO 2's phase, as LFO 1's."},
    });
    for (int c = 0; c < 2; c++) {
        const std::string X(1, char('A' + c)), esp = "ESP-" + X;
        for (int k = 0; k < kChipParams; k++) {
            K& p = i.params[size_t(cp(c, k))];
            if (k == Algo)
                p.help = "The algorithm " + esp + " runs, one of the 42 in ROM, loaded as its Algo page loads one (with its first "
                         "variation, or the Variation set in the same move).";
            else if (k == Var)
                p.help = "The variation of " + esp + "'s algorithm: its parameter and modulation values as the ROM holds them. "
                         "\"the effect's own\": the effect holds values of its own (as most ROM effects do), which no "
                         "variation loads back.";
            else if (k == Knob)
                p.help = std::string("Tweak Knob ") + char('1' + c) + " (DP Cntr" + char('1' + c) +
                         " as a modulation source), as the Tweak page sets it; named as the effect names it.";
            else if (k >= Mix0 && k < Par0)
                p.help = "A parameter of " + esp + "'s mixer, named and shown as its Params page shows it; which ones depends on "
                         "the routing.";
            else if (k >= Par0 && k < Tweak0)
                p.help = "A parameter of the algorithm " + esp + " runs, in its Params pages' order, named and shown as they "
                         "show it (a modulated one by its value, not \"ModN\"). Hidden where the algorithm has fewer, or "
                         "hides it for these values.";
            else if (k >= Tweak0 && k < Mod0)
                p.help = "A Set Tweak slot of " + esp + " (Param " + X + std::to_string(k - Tweak0 + 1) +
                         "): the algorithm parameter the Tweak page offers there, or Undefined.";
            else {
                const int f = (k - Mod0) % 8;
                static const char* const kHelp[8] = {
                    "The slot's modulation source. Note, ModWheel, PitchBnd, Velocity and the foot switches are MIDI and "
                    "rear-panel sources: they do not move in the plugin.",
                    "The source value where the modulation starts.",
                    "The source value where it ends.",
                    "The curve from source to destination.",
                    "What the slot modulates: a mixer or algorithm parameter of this chip, or Off.",
                    "Additive: the modulation adds up to Range to the parameter's value. Absolute: it sweeps the parameter "
                    "from Dest Min to Dest Max.",
                    "With Absolute, the destination's value at the source's minimum, in its own units.",
                    "With Absolute, the destination's value at the source's maximum. With Additive, the Range (20 raw "
                    "steps a percent, as the unit stores it)."};
                p.help = kHelp[f];
            }
        }
    }
    i.roms = {
        {"high EPROM (27C040)", {524288}, {{"aff2b46eb063241be9368d6d4c7f5b24e6d1f2006afc5a3931121b68439c9349", "1.10"}}, {"high"}},
        {"low EPROM (27C040)", {524288}, {{"29900a7c9f2aa19f306e48f05d5ed98b71e81050533ef01a96e193129f7f3fa8", "1.10"}}, {"low"}},
    };
    i.about = "An emulation of a 1990s two-processor effects unit running its own OS and effect programs. "
              "Bring your own 1.10 ROM images (the high and low EPROMs). Not affiliated with or endorsed by the maker.";
    i.panel = dppro_layout();
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace dpproplug
