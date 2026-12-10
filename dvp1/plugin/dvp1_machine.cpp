#include "dvp1_machine.hpp"
#include "dvp1_panel.hpp"
#include "../core/engine.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace dvp1plug {
namespace {

using dvp1::kNumParams;
using dvp1::kParams;

// The host's parameters, in this order (never reorder: hosts key automation by id, and presets set
// the first values.size() in table order):
//   0 program, 1 mode, 2 chorus, 3 unison,
//   4 .. 4 + 34    the program's parameters 11-74 (kParams 0-34),
//   39 .. 46       the unit's global parameters 81-88 (kParams 35-42),
//   47 ..          tune and the levels (not the firmware's settings).
enum P { Program = 0, Mode, Chorus, Unison, FirstNum };
constexpr int kNumProgParams = 35;   // 11-74
constexpr int Tune = FirstNum + kNumParams, Input = Tune + 1, Direct = Tune + 2, Effect = Tune + 3, Output = Tune + 4,
              NumParams = Tune + 5;
constexpr float kInMin = -24, kInMax = 24, kOutMin = -30, kOutMax = 6;   // dB

const char* const kModeNames[4] = {"Vocoder", "Harmonize", "Internal Wave", "Pitch Shift"};

// How each of the firmware's parameters appears to the host (names from the owner's manual).
struct Ui {
    const char* id;
    const char* name;
    const char* group;
    const char* short_name;
    std::vector<std::string> choices;   // empty: an Int with the firmware's own numbers
    int base = 0;                       // Choice: the firmware value of the first name
    bool off_first = false;             // Choice: notes 1-5, "off" then -12 .. +12
    const char* help;
};

std::vector<std::string> note_names() {   // C1 (24) .. C6 (84), as the unit shows them
    static const char* n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    std::vector<std::string> v;
    for (int k = 24; k <= 84; k++) v.push_back(std::string(n[k % 12]) + std::to_string(k / 12 - 1));
    return v;
}
std::vector<std::string> interval_names() {
    std::vector<std::string> v{"off"};
    for (int k = -12; k <= 12; k++) v.push_back(k > 0 ? "+" + std::to_string(k) : std::to_string(k));
    return v;
}

const std::vector<Ui>& ui() {
    static const std::vector<Ui> t = [] {
        const std::vector<std::string> offon{"off", "on"}, endis{"disable", "enable"};
        std::vector<Ui> u = {
            {"formant_shift", "Formant Shift", "Formant", "Shift", {}, 0, false,
             "Shifts the formants: - expands (a slower, older or male voice), + reduces (a shriller, child's or female voice)."},
            {"kbd_track", "Kbd Track", "Formant", "Kbd Track", {"off", "half", "full"}, 0, false,
             "How far the formants follow the played note."},
            {"window_length", "Window Length", "Formant", "Window Length", {}, 0, false,
             "The length of the window the input's formants are analysed over."},
            {"breath_bypass", "Breath Bypass Level", "Formant", "Breath Bypass", {}, 0, false,
             "How much of the input's breath noise and consonants passes straight through (vocoder mode)."},
            {"level_threshold", "Level Threshold", "Formant", "Level Threshold", {}, 0, false,
             "The input level the vocoder treats as voiced (vocoder mode)."},
            {"pitch_threshold", "Pitch Threshold", "Formant", "Pitch Threshold", {}, 0, false,
             "The pitch detector's threshold (vocoder mode)."},
            {"waveform", "Internal Waveform", "Internal", "Waveform",
             {"Female \"a\" 1", "Female \"a\" 2", "Male \"a\" 1", "Male \"a\" 2", "Male \"a\" 3", "Female \"la\"",
              "Female \"lu\"", "Male \"wo\""},
             1, false, "The recorded voice the internal wave mode plays (each change reloads both DSPs, as on the unit)."},
            {"peg_attack", "Pitch EG Attack", "Pitch EG", "Attack", {}, 0, false, "Pitch envelope attack time."},
            {"peg_decay", "Pitch EG Decay", "Pitch EG", "Decay", {}, 0, false, "Pitch envelope decay time."},
            {"peg_polarity", "Pitch EG Polarity", "Pitch EG", "Polarity", {}, 0, false,
             "Pitch envelope direction (1 or 2, as the owner's manual draws them)."},
            {"peg_intensity", "Pitch EG Intensity", "Pitch EG", "Intensity", {}, 0, false, "Pitch envelope depth."},
            {"dca_attack", "DCA EG Attack", "DCA EG", "Attack", {}, 0, false, "Amplitude envelope attack time."},
            {"dca_release", "DCA EG Release", "DCA EG", "Release", {}, 0, false, "Amplitude envelope release time."},
            {"mg_frequency", "MG Frequency", "MG", "Frequency", {}, 0, false, "Modulation generator (LFO) rate."},
            {"mg_delay", "MG Delay", "MG", "Delay", {}, 0, false, "Delay before the modulation starts after a note."},
            {"mg_pitch", "MG Pitch", "MG", "Pitch", {}, 0, false, "Modulation depth on pitch (vibrato)."},
            {"mg_dca", "MG DCA", "MG", "DCA", {}, 0, false, "Modulation depth on level (tremolo)."},
            {"bend_pitch", "Bend Pitch", "Bend", "Pitch", {}, 0, false, "Pitch bend range in semitones."},
            {"bend_formant", "Bend Formant", "Bend", "Formant", offon, 0, false, "The pitch bender moves the formants too."},
            {"portamento", "Portamento Time", "Portamento", "Time", {}, 0, false, "Glide time between notes."},
            {"hold", "Hold", "Portamento", "Hold", offon, 0, false, "Notes hold after their note-off."},
            {"key_note", "Key Note", "Harmonize", "Key Note", note_names(), 24, false,
             "The reference note for MIDI control of the harmony: a key played here gives no shift."},
            {"key_change", "Key Change", "Harmonize", "Key Change", endis, 0, false, "MIDI notes change the harmony's key."},
            {"chord_memory", "Chord Memory", "Harmonize", "Chord Memory", endis, 0, false,
             "The chord notes 1-5 sound without MIDI notes."},
            {"note1", "Chord Note 1", "Chord", "Note 1", interval_names(), 0, true, "A harmony voice, semitones from the input."},
            {"note2", "Chord Note 2", "Chord", "Note 2", interval_names(), 0, true, "A harmony voice, semitones from the input."},
            {"note3", "Chord Note 3", "Chord", "Note 3", interval_names(), 0, true, "A harmony voice, semitones from the input."},
            {"note4", "Chord Note 4", "Chord", "Note 4", interval_names(), 0, true, "A harmony voice, semitones from the input."},
            {"note5", "Chord Note 5", "Chord", "Note 5", interval_names(), 0, true,
             "A harmony voice, semitones from the input (not heard while chorus is on: chorus takes its voice)."},
            {"coarse", "Pitch Shift Coarse", "Shift Level", "Coarse", {}, 0, false, "Pitch shift in semitones."},
            {"fine", "Pitch Shift Fine", "Shift Level", "Fine", {}, 0, false, "Cents added to the coarse shift."},
            {"chorus_speed", "Chorus Speed", "Chorus", "Speed", {}, 0, false, "Chorus rate: 1 slow .. 4 fast."},
            {"chorus_intensity", "Chorus Intensity", "Chorus", "Intensity", {}, 0, false, "Chorus depth: 1 shallow .. 4 deep."},
            {"chorus_effect", "Chorus Effect", "Chorus", "Effect", {}, 0, false, "How much chorus is mixed in."},
            {"unison_detune", "Unison Detune", "Unison", "Detune", {}, 0, false, "Detuning between the unison voices."},
            {"gate_threshold", "Gate Threshold", "Gate", "Threshold", {}, 0, false,
             "The input gate's threshold (the unit's setting, kept in its memory, not in a program)."},
            {"gate_decay", "Gate Decay", "Gate", "Decay", {}, 0, false, "The input gate's decay."},
            {"midi_channel", "MIDI Channel", "MIDI", "Channel", {}, 0, false, "The unit's MIDI receive channel."},
            {"midi_enable", "MIDI Enable", "MIDI", "Enable", {"note data", "all"}, 1, false,
             "What the unit takes from MIDI: notes only, or everything (program changes, bend, SysEx...)."},
            {"omni", "Omni", "MIDI", "Omni", offon, 0, false, "Take MIDI on every channel."},
            {"key_window_bottom", "Key Window Bottom", "MIDI", "Key W. Bottom", note_names(), 24, false,
             "The lowest MIDI note the unit plays."},
            {"key_window_top", "Key Window Top", "MIDI", "Key W. Top", note_names(), 24, false, "The highest MIDI note the unit plays."},
            {"foot_switch", "Foot Switch", "MIDI", "Foot Switch", {"disable", "mode 1", "mode 2"}, 0, false,
             "What the unit does with a foot switch on MIDI (controller 64)."},
        };
        return u;
    }();
    return t;
}

float to_host(int i, int fw) {
    const Ui& u = ui()[size_t(i)];
    if (u.choices.empty()) return float(fw);
    if (u.off_first) return fw == dvp1::kOff ? 0.0f : float(fw + 13);
    return float(fw - u.base);
}
int to_fw(int i, float host) {
    const Ui& u = ui()[size_t(i)];
    const int v = int(std::lround(host));
    if (u.choices.empty()) return std::clamp(v, kParams[i].lo, kParams[i].hi);
    const int idx = std::clamp(v, 0, int(u.choices.size()) - 1);
    if (u.off_first) return idx == 0 ? dvp1::kOff : idx - 13;
    return idx + u.base;
}
std::string fw_text(int i, int fw) {
    const Ui& u = ui()[size_t(i)];
    if (!u.choices.empty()) {
        const int idx = int(std::lround(to_host(i, fw)));
        return idx >= 0 && idx < int(u.choices.size()) ? u.choices[size_t(idx)] : std::to_string(fw);
    }
    return std::to_string(fw);
}

// Whether the editor shows a parameter now: the firmware accepts it in this mode (and the owner's
// manual marks 14-16 "vocoder mode only"); the chorus and unison settings while those are on.
bool shown(int i, const dvp1::Settings& s) {
    const auto& d = kParams[i];
    if (!dvp1::editable(d, s.mode)) return false;
    if ((d.number >= 14 && d.number <= 16) && s.mode != dvp1::ModeVocoder) return false;
    if (d.number >= 71 && d.number <= 73 && !s.chorus) return false;
    if (d.number == 74 && !s.unison) return false;
    return true;
}

// The factory program 15 Harmonize (ROM 7A00, slot 4), as read by the firmware's own decode in
// settings.hpp, and the globals after the firmware's cold start: the parameters' defaults. The unit
// itself starts cold on 11 Vocoder, which is silent until MIDI notes arrive; a fresh instance opens
// on 15, which sounds on any input, so the first set of settings types only PROGRAM 1 5.
constexpr int kDefaultSlot = 4, kDefaultMode = dvp1::ModeHarmonize, kDefaultChorus = 0, kDefaultUnison = 0;
const int kDefault[kNumParams] = {0, 0, 8, 7, 1, 2, 5, 0, 4, 1, 10, 2, 2, 8, 7, 8, 0, 2, 0, 0, 0, 60,
                                  0, 1, 0, 4, 7, dvp1::kOff, dvp1::kOff, 0, 29, 3, 3, 2, 3,
                                  1, 3, 1, 2, 1, 24, 84, 1};

class Dvp1Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        const auto& rom = roms.bytes(0);
        if (rom.size() != size_t(dvp1::kRomSize)) {
            *err = "the program EPROM must be 32 KB";
            return false;
        }
        rom_.assign(rom.begin(), rom.end());
        const bool bat = state.size() == size_t(dvp1::Engine::kBattery);
        if (!engine_.boot(rom_.data(), rom_.size(), bat ? reinterpret_cast<const uint8_t*>(state.data()) : nullptr,
                          bat ? state.size() : 0)) {
            *err = "the firmware did not start (not the DVP-1's 850803 EPROM?)";
            return false;
        }
        return true;
    }

    void prepare(int host_rate, int max_block) override {
        engine_.prepare(host_rate, max_block);
        const long lat = engine_.latency();
        dry_.assign(size_t(lat + max_block + 8), 0.0f);
        dry_lat_ = int(lat);
        dry_w_ = 0;
        mono_.assign(size_t(max_block), 0.0f);
        wet_.assign(size_t(max_block), 0.0f);
    }
    long latency() const override { return engine_.latency(); }
    bool live_readouts() const override { return true; }
    // The unit holds a note for good with HOLD on in internal wave mode (no input needed). Every other
    // setting reports Info::tail_seconds.
    double tail_seconds() const override {
        const auto s = engine_.snapshot();
        if (s.now_ok && s.now.mode == dvp1::ModeIntWave && s.now.val[dvp1::param_index(48)] == 1)
            return std::numeric_limits<double>::infinity();
        return -1.0;
    }

    void set_params(const std::vector<float>& v) override {
        offer_.host_set(v);
        in_db_ = v[Input], out_db_ = v[Output];
        direct_.store(std::clamp(v[Direct], 0.0f, 10.0f) / 10.0f, std::memory_order_relaxed);
        effect_.store(std::clamp(v[Effect], 0.0f, 10.0f) / 10.0f, std::memory_order_relaxed);
        out_gain_.store(std::pow(10.0f, out_db_ / 20.0f), std::memory_order_relaxed);
        engine_.set_input_gain(std::pow(10.0f, in_db_ / 20.0f));
        tune_ = v[Tune];
        engine_.set_pot(0, tune_pot(tune_));

        // what the host changed since it last sent (or adopted) its values: only those are typed
        const auto snap = engine_.snapshot();
        if (snap.done_serial == serial_) pending_ = dvp1::Settings{};
        const bool first = host_.empty();
        auto changed = [&](int i) { return first || std::abs(v[size_t(i)] - host_[size_t(i)]) > 1e-4f; };
        if (!first && changed(Program)) pending_ = dvp1::Settings{};   // a new program: its own values stand
        bool any = false;
        if (changed(Program)) pending_.slot = int8_t(std::clamp(int(std::lround(v[Program])), 0, 63)), any = true;
        if (changed(Mode)) pending_.mode = int8_t(std::clamp(int(std::lround(v[Mode])), 0, 3)), any = true;
        if (changed(Chorus)) pending_.chorus = int8_t(v[Chorus] > 0.5f), any = true;
        if (changed(Unison)) pending_.unison = int8_t(v[Unison] > 0.5f), any = true;
        for (int i = 0; i < kNumParams; i++)
            if (changed(FirstNum + i)) {
                pending_.val[i] = int16_t(to_fw(i, v[size_t(FirstNum + i)]));
                pending_.want |= uint64_t(1) << i;
                any = true;
            }
        host_ = v;
        if (any) engine_.set_target({pending_, ++serial_});
        // before audio starts, type it here so the first block hears it (a session load, an
        // offline render); once audio runs, the audio thread's driver types it
        if (any && !audio_started_.load(std::memory_order_acquire)) {
            int free = 0;
            if (owner_.compare_exchange_strong(free, 1, std::memory_order_acq_rel)) {
                if (!audio_started_.load(std::memory_order_acquire)) engine_.run_until_idle();
                owner_.store(0, std::memory_order_release);
            }
        }
    }
    void adopted(const std::vector<float>& values) override { host_ = values; }

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        const auto s = engine_.snapshot();
        if (!s.valid || !s.now_ok) return o;
        const auto& n = s.now;
        refresh_names();
        o.choices = choices_;
        const std::string pname = n.slot >= 0 && n.slot < 64 ? names_[size_t(n.slot)] : "?";
        o.param[Program] = pname;
        o.param[Mode] = kModeNames[n.mode & 3];
        o.param[Chorus] = n.chorus ? "on" : "off";
        o.param[Unison] = n.unison ? "on" : "off";
        for (int i = 0; i < kNumParams; i++)
            if (shown(i, n)) o.param[size_t(FirstNum + i)] = fw_text(i, n.val[i]);
        char b[32];
        std::snprintf(b, sizeof b, "%+.1f", double(tune_));
        o.param[Tune] = b;
        std::snprintf(b, sizeof b, "%+.1f dB", double(in_db_));
        o.param[Input] = b;
        std::snprintf(b, sizeof b, "%.1f", double(direct_.load() * 10.0f));
        o.param[Direct] = b;
        std::snprintf(b, sizeof b, "%.1f", double(effect_.load() * 10.0f));
        o.param[Effect] = b;
        std::snprintf(b, sizeof b, "%+.1f dB", double(out_db_));
        o.param[Output] = b;
        // the display as text: program, parameter, value
        std::string disp;
        for (int g = 0; g < 6; g++) {
            disp += seg_char(s.seg[g]);
            if (s.seg[g] & 0x80) disp += '.';
            if (g == 1 || g == 3) disp += "  ";
        }
        o.panel = disp;
        if (s.busy) o.status = "typing on the panel...";
        else if (edited_) o.status = "program " + pname.substr(0, 2) + " edited (not written to the unit's memory)";
        return o;
    }

    std::vector<kit::Preset> presets() const override {
        std::vector<kit::Preset> out;
        for (int slot = 0; slot < 64; slot++) {
            const dvp1::Settings s = dvp1::settings_of_record(rom_.data() + dvp1::kRomFactory + 24 * slot, slot);
            kit::Preset p;
            char name[48];
            std::snprintf(name, sizeof name, "%d%d %s (factory)", slot / 8 + 1, slot % 8 + 1, kModeNames[s.mode & 3]);
            p.name = name;
            p.values.assign(size_t(FirstNum + kNumProgParams), 0.0f);
            p.values[Program] = float(slot);
            p.values[Mode] = float(s.mode);
            p.values[Chorus] = float(s.chorus);
            p.values[Unison] = float(s.unison);
            for (int i = 0; i < kNumProgParams; i++) p.values[size_t(FirstNum + i)] = to_host(i, s.val[i]);
            out.push_back(std::move(p));
        }
        return out;
    }

    // The battery RAM: the 64 programs, the edit buffer, the globals.
    std::string state() const override { return engine_.battery(); }

    void panel_key(int id, bool down) override {
        if (id >= 0 && id < NumKeys) engine_.panel_key(id, down);
    }
    void panel_input(int id, float v) override {
        if (id == InEdit) engine_.set_pot(2, std::clamp(int(std::lround(v)), 0, 255));
        else if (id == InWrite) engine_.set_write_switch(v > 0.5f);
    }
    kit::PanelState panel() const override {
        kit::PanelState st;
        const auto s = engine_.snapshot();
        if (!s.valid) return st;
        st.valid = true;
        st.digits.assign(s.seg, s.seg + 6);
        st.leds.assign(NumLeds, 0);
        for (int b = 0; b < 8; b++) {
            st.leds[size_t(LedKeys + b)] = (s.led40 >> b & 1) ? 255 : 0;
            st.leds[size_t(LedMidi + b)] = (s.led80 >> b & 1) ? 255 : 0;
        }
        // INPUT LEVEL: the input as the ADC gets it, the peak since the last look falling 20 dB/s (kit::PeakMeter;
        // the AN6887's own timing is not documented)
        const float db = engine_.input_meter().level_db();
        for (int k = 0; k < 4; k++) st.leds[size_t(LedLevel + k)] = db >= kLevelDb[k] ? 255 : 0;
        if (s.driver_key >= 0) st.held.push_back(s.driver_key);
        if (s.adopt_serial) {
            const auto& a = s.adopt;
            st.adopt.assign(size_t(Tune), std::nanf(""));
            if (a.slot >= 0) {
                st.adopt[Program] = float(a.slot);
                st.adopt[Mode] = float(a.mode);
                st.adopt[Chorus] = float(a.chorus);
                st.adopt[Unison] = float(a.unison);
                for (int i = 0; i < kNumParams; i++) st.adopt[size_t(FirstNum + i)] = to_host(i, a.val[i]);
            }
            st.adopt_serial = s.adopt_serial;
        }
        offer_.report(st);   // withdrawn if the host has moved what the firmware offers
        return st;
    }

    void midi(const uint8_t* bytes, int n, int offset) override { engine_.midi(bytes, n, offset); }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        int free = 0;
        if (!owner_.compare_exchange_strong(free, 2, std::memory_order_acq_rel)) {   // the control side is typing
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        audio_started_.store(true, std::memory_order_release);
        const float dir = direct_.load(std::memory_order_relaxed), eff = effect_.load(std::memory_order_relaxed),
                    go = out_gain_.load(std::memory_order_relaxed);
        int done = 0;
        while (done < n) {
            const int m = std::min(n - done, int(mono_.size()));
            std::copy(in[0] + done, in[0] + done + m, mono_.begin());
            engine_.process(mono_.data(), wet_.data(), m);
            // the direct path: the input, delayed to line up with the effect's latency
            const size_t len = dry_.size();
            for (int i = 0; i < m; i++) {
                dry_[dry_w_] = mono_[size_t(i)];
                const size_t r = (dry_w_ + len - size_t(dry_lat_)) % len;
                dry_w_ = (dry_w_ + 1) % len;
                const float y = go * (eff * wet_[size_t(i)] + dir * dry_[r]);
                out_l[done + i] = y;
                out_r[done + i] = y;
            }
            done += m;
        }
        owner_.store(0, std::memory_order_release);
    }

private:
    static int tune_pot(float t) { return std::clamp(int(std::lround(128.0f + t * 25.5f)), 0, 255); }
    static char seg_char(uint8_t s) {
        switch (s & 0x7F) {
            case 0x3F: return '0'; case 0x06: return '1'; case 0x5B: return '2'; case 0x4F: return '3';
            case 0x66: return '4'; case 0x6D: return '5'; case 0x7D: return '6'; case 0x07: case 0x27: return '7';
            case 0x7F: return '8'; case 0x6F: return '9'; case 0x77: return 'A'; case 0x7C: return 'b';
            case 0x39: return 'C'; case 0x5E: return 'd'; case 0x79: return 'E'; case 0x71: return 'F';
            case 0x3D: return 'G'; case 0x76: return 'H'; case 0x38: return 'L'; case 0x73: return 'P';
            case 0x50: return 'r'; case 0x78: return 't'; case 0x5C: return 'o'; case 0x40: return '-';
            case 0x46: return '1';   // the "-1" glyph of -10 .. -19 (shown as 1 after a minus)
            case 0x00: return ' ';
            default: return '?';
        }
    }
    // The program names from the stored programs' modes ("11 Vocoder"), refreshed from the battery
    // RAM; the choices pointer changes only when a name does.
    void refresh_names() const {
        const std::string bat = engine_.battery();
        const auto* r = reinterpret_cast<const uint8_t*>(bat.data());
        std::vector<std::string> names(64);
        for (int slot = 0; slot < 64; slot++)
            names[size_t(slot)] = std::to_string(slot / 8 + 1) + std::to_string(slot % 8 + 1) + " " +
                                  kModeNames[r[24 * slot + 23] & 3];
        // edited: the edit buffer (8700) against the stored copy (871F)
        edited_ = std::memcmp(r + dvp1::kRamEdit, r + dvp1::kRamEdit + 0x1F, 24) != 0;
        if (!choices_ || names != names_) {
            names_ = names;
            auto c = std::make_shared<std::vector<kit::Readouts::Choice>>(size_t(NumParams));
            (*c)[Program].names = names_;
            choices_ = c;
        }
    }

    dvp1::Engine engine_;
    std::vector<uint8_t> rom_;
    std::atomic<int> owner_{0};   // 0 free, 1 control (typing before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    // control thread
    std::vector<float> host_;
    dvp1::Settings pending_;
    uint32_t serial_ = 0;
    float in_db_ = 0, out_db_ = 0, tune_ = 0;
    mutable kit::FirmwareOffer offer_;
    mutable std::vector<std::string> names_;
    mutable std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices_;
    mutable bool edited_ = false;
    // levels (audio thread reads)
    std::atomic<float> direct_{0.0f}, effect_{1.0f}, out_gain_{1.0f};
    // audio thread
    std::vector<float> dry_, mono_, wet_;
    size_t dry_w_ = 0;
    int dry_lat_ = 0;
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
    if (!roms.complete()) {
        *err = "ROM missing";
        return nullptr;
    }
    auto m = std::make_unique<Dvp1Machine>();
    if (!m->boot(roms, state, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon DVP-1";
    i.state_tag = "DVP1KIT";
    i.settings_name = "ReflecticonDVP1";
    i.rom_env = "DVP1_ROMPATH";
    i.inputs = 1;
    i.tail_seconds = 10;
    i.own_mix = true;   // DIRECT LEVEL and EFFECT LEVEL are the panel's knobs: they are the wet/dry
    i.midi_input = true;
    i.hide_unused = true;
    using K = kit::Param;
    std::vector<std::string> modes(kModeNames, kModeNames + 4);
    i.params = {
        {"program", "Program", K::Int, 0, 63, kDefaultSlot, {}, ""},
        {"mode", "Mode", K::Choice, 0, 3, kDefaultMode, modes, ""},
        // off / on lists rather than Bools: a JUCE AudioParameterBool keeps whatever fraction a host
        // sets, which a saved state (0 or 1) cannot give back exactly (pluginval's state test)
        {"chorus", "Chorus", K::Choice, 0, 1, kDefaultChorus, {"off", "on"}, ""},
        {"unison", "Unison", K::Choice, 0, 1, kDefaultUnison, {"off", "on"}, ""},
    };
    i.params[Program].listed = true;
    for (int k = 0; k < kNumParams; k++) {
        const Ui& u = ui()[size_t(k)];
        const auto& d = kParams[k];
        K p;
        p.id = u.id;
        p.name = u.name;
        if (u.choices.empty()) {
            p.kind = K::Int;
            p.min = float(d.lo), p.max = float(d.hi);
        } else {
            p.kind = K::Choice;
            p.choices = u.choices;
            p.min = 0, p.max = float(u.choices.size() - 1);
        }
        p.def = to_host(k, kDefault[k]);
        p.help = u.help;
        p.group = u.group;
        p.short_name = u.short_name;
        i.params.push_back(p);
    }
    i.params.push_back({"tune", "Tune", K::Float, -5, 5, 0, {}, ""});
    i.params.push_back({"input", "Input", K::Float, kInMin, kInMax, 0, {}, "dB"});
    i.params.push_back({"direct", "Direct Level", K::Float, 0, 10, 0, {}, ""});
    i.params.push_back({"effect", "Effect Level", K::Float, 0, 10, 10, {}, ""});
    i.params.push_back({"output", "Total Level", K::Float, kOutMin, kOutMax, 0, {}, "dB"});
    // group positions: in table order within each group
    {
        std::map<std::string, int> pos;
        for (auto& p : i.params)
            if (!p.group.empty()) p.group_pos = pos[p.group]++;
    }
    kit::group(i.params, "Program", {{"program", "Program"}, {"mode", "Mode"}});
    kit::group(i.params, "Chorus", {{"chorus", "Chorus"}, {"chorus_speed", "Speed"}, {"chorus_intensity", "Intensity"},
                                    {"chorus_effect", "Effect"}});
    kit::group(i.params, "Unison", {{"unison", "Unison"}, {"unison_detune", "Detune"}});
    kit::group(i.params, "In / Out", {{"tune", "Tune"}, {"input", "Input"}, {"direct", "Direct Level"},
                                      {"effect", "Effect Level"}, {"output", "Total Level"}});
    i.groups = {"Program", "In / Out", "Formant", "Internal", "Harmonize", "Chord", "Shift Level", "Pitch EG", "DCA EG",
                "MG", "Bend", "Portamento", "Chorus", "Unison", "Gate", "MIDI"};
    // Two pages: the program's parameters (11-74) and the unit's globals (81-88: gate, MIDI); Program
    // and In / Out on both. With no ROMs the paged boxes leave (nothing says which the mode uses), so
    // the editor is the ROM button, Mode and the levels.
    {
        auto page_of = [](const std::string& g) -> std::string {
            if (g == "Program" || g == "In / Out") return "";
            return g == "Gate" || g == "MIDI" ? "global: " : "program: ";
        };
        for (auto& p : i.params)
            if (!p.group.empty()) p.group = page_of(p.group) + p.group;
        for (auto& g : i.groups) g = page_of(g) + g;
        i.pages = {{"Program", "program: "}, {"Gate / MIDI", "global: "}};
    }
    kit::describe(i.params, {
        {"program", "The program (bank and number, 11-88), recalled on the unit's PROGRAM key. Its settings come back to these controls."},
        {"mode", "The program's mode, set on the unit's mode keys: vocoder and internal wave are played from MIDI notes; harmonize adds voices; pitch shift transposes."},
        {"chorus", "The unit's CHORUS key (it takes one of the five voices)."},
        {"unison", "The unit's UNISON key."},
        {"tune", "The TUNE knob (vocoder and internal wave modes): the knob's travel, centre 0; about -50 cents at the left end (measured: -49)."},
        {"input", "The input level before the converter: 0 dB puts the plugin's full scale at the converter's full scale."},
        {"direct", "DIRECT LEVEL: the dry input in the unit's mixed output (0-10; the pot's curve is not modelled, the gain is the knob position / 10)."},
        {"effect", "EFFECT LEVEL: the processed signal in the unit's mixed output (0-10, as Direct Level)."},
        {"output", "TOTAL LEVEL: the mixed output's level."},
    });
    i.roms = {
        {"program EPROM (IC6, 850803)", {32768}, {{"8ac28d9e36eedc4c82d3b9a510c56dd95f47be3ea2ae1caec2c342beb8d6120b", "850803"}},
         {"850803", "dvp1", "dvp-1", "ic6"}},
    };
    i.about = "An emulation of a 1985 MIDI voice processor running its own firmware and DSP programs, from the service manual. "
              "Bring your own program EPROM image. Not affiliated with or endorsed by the maker.";
    i.panel = dvp1_layout();
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace dvp1plug
