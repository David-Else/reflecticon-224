#include "vverb_unit.hpp"
#include <algorithm>
#include <cstring>
#include "sharc/sharc_jit.hpp"
#include <cmath>
#include <cstring>

namespace vverb {

// ---------------------------------------------------------------- link
// Words in a boot block, as the ARM sends them in link words (ADSP-21161 loader tags: zero-init
// blocks carry no data, 48-bit blocks three words per instruction, 64-bit blocks two).
static uint32_t payload_words(uint32_t count, uint32_t tag) {
    if (tag < 4 || (tag >= 7 && tag <= 10) || tag == 15 || tag == 17 || tag > 22) return 0;
    if (tag == 6 || tag == 13 || tag == 14 || tag == 22) return count * 3;
    if (tag == 16 || tag == 18) return count * 2;
    return count;
}

void Link::dsp_reset() {
    st_ = BOOT_KERNEL;
    n_ = 0;
    boot.clear();
    boot_complete = false;
}

uint32_t Link::reply_for_next_word() {
    // the SHARC's SPI handler writes SPITX on every word it takes (measured: SOURCE.md)
    return board && board->audio_running ? board->spi_tx : 0;
}

void Link::word(uint32_t w) {
    switch (st_) {
    case BOOT_KERNEL:
        boot.push_back(w);
        if (++n_ == 0x180) st_ = BOOT_HDR, n_ = 0;
        return;
    case BOOT_HDR:
        boot.push_back(w);
        hdr_[n_++] = w;
        if (n_ == 3) {
            n_ = 0;
            if (hdr_[2] == 0) { st_ = BOOT_FINAL; return; }
            left_ = payload_words(hdr_[0], hdr_[2]);
            st_ = left_ ? BOOT_DATA : BOOT_HDR;
        }
        return;
    case BOOT_DATA:
        boot.push_back(w);
        if (--left_ == 0) st_ = BOOT_HDR;
        return;
    case BOOT_FINAL:
        boot.push_back(w);
        if (++n_ == 0x180) st_ = RUN, n_ = 0, pend_ = 0, boot_complete = true;
        return;
    case RUN:
        break;
    }
    // run time: the command protocol, decoded only to count writes (a write: header with bits 31
    // and 30, then the value; a read: header with bit 31, then the same header again to close it)
    if (pend_ == 'w') pend_ = 0, write_cmds++;
    else if (pend_ == 'r') { if ((w & 0x80000000u) && (w & 0x7FFFFFu) == pa_) pend_ = 0; }
    else if (w & 0x80000000u) pa_ = w & 0x7FFFFFu, pend_ = (w & 0x40000000u) ? 'w' : 'r';
    if (board && board->audio_running && !board->spi_q.push(w)) dropped++;
}

// ---------------------------------------------------------------- unit
Unit::Unit() : sys([] {
    vv7::Config c;
    c.dsp_flag_half_period = 0xFFFFFFFFu;   // the DSP flag is toggled here, once per DSP block [A2]
    return c;
}()) {
    sys.slave = &link;
    // DSP reset: 0x1000_1010 bit 4, driven low then high by the firmware's DSP bring-up [I]. A
    // rising edge starts a new boot on the SHARC side.
    sys.on_glue_write = [this](uint32_t a, uint32_t v) {
        if (a == 0x10001010) {
            if ((v & 0x10) && !(last_ctl_ & 0x10)) link.dsp_reset();
            last_ctl_ = v;
        }
    };
}

bool Unit::jit_active() const {
#ifdef SH_JIT
    return board.core.jit && !board.core.jit->refused();
#else
    return false;   // no translator in this build
#endif
}

bool Unit::power_on(const std::vector<uint8_t>& flash, bool jit, std::string* err, double quiet_ms, double max_ms) {
    if (flash.size() != sys.flash.size()) {
        *err = "the flash image is not 512 KB";
        return false;
    }
    sys.flash = flash;
    board.core.use_jit(jit);
    vv_arm7_jump(sys.cpu(), 0);   // system reset into the flash at 0 (the A7S boot ROM has run: SOURCE.md)
    // 1. the ARM alone until it has sent the SHARC its boot stream; the flag runs at the 96 kHz
    //    block rate meanwhile (nothing reads it before the SHARC exists)
    while (!link.boot_complete && ms() < 3000) {
        sys.run(2667);
        sys.glue.dsp_flag = !sys.glue.dsp_flag;
    }
    if (!link.boot_complete) {
        *err = "the firmware did not boot the DSP within 3 s (is this the REV2496 v1.2 flash image?)";
        return false;
    }
    try {
        std::vector<uint8_t> img(4 * link.boot.size());
        std::memcpy(img.data(), link.boot.data(), img.size());
        board.load_boot_stream(img, 0);
        board.boot();
    } catch (std::exception& e) {
        *err = std::string("the DSP did not boot from the ARM's stream: ") + e.what();
        return false;
    }
    link.board = &board;
    // decode tables for MODE1 combinations not met yet: power-on meets 6, all 14 algorithms on
    // both engines 7 [E]; a few spare so that the audio thread does not allocate one
    board.core.reserve_tables(4);
    // 2. pacing: one DSP block per (frames in a block) x (ARM steps per frame), with the frame
    //    rate the firmware set and the frames counted on the first block
    uint32_t ri = sys.r32(ram.rate_index);
    for (int e = 0; e < 3; e++)
        if (sys.r32(ram.midi_channel[e]) > 15) ri |= 0x100;
    if (ri > 3) {
        *err = "the firmware's RAM is not laid out as v1.2's (rate or MIDI channel out of range)";
        return false;
    }
    static const int kRates[4] = {44100, 48000, 88200, 96000};
    rate_hz_ = kRates[ri];
    try {
        board.in_n = 0;
        board.in_pos = board.out_n = 0;
        board.run_block();
    } catch (std::exception& e) {
        *err = std::string("the DSP stopped: ") + e.what();
        return false;
    }
    frames_per_block_ = int(board.out_n);
    if (frames_per_block_ <= 0) {
        *err = "the DSP moved no audio in its first block";
        return false;
    }
    steps_per_block_ = uint32_t(std::lround(frames_per_block_ * 16e6 / rate_hz_));
    // 3. the power-on loads: co-run until the link has carried no DSP write for quiet_ms
    try {
        settle(quiet_ms, max_ms);
    } catch (std::exception& e) {
        *err = std::string("the DSP stopped during power-on: ") + e.what();
        return false;
    }
    // each quadrature state of a turned encoder lasts one timer tick (as the firmware set its timer),
    // in whole DSP blocks: the tick's handler reads the panel chain and decodes the quadrature [S]
    const uint64_t tick = uint64_t(sys.timer0.load + 1) * sys.steps_per_timer_count();
    quad_blocks_ = std::max(1, int((tick + steps_per_block_ - 1) / steps_per_block_));
    return true;
}

double Unit::settle(double quiet_ms, double max_ms) {
    const double t0 = ms();
    uint64_t n = link.write_cmds;
    double last = t0;
    board.in_n = 0;
    while (ms() - t0 < max_ms) {
        board.in_pos = board.out_n = 0;
        run_block();
        if (link.write_cmds != n) n = link.write_cmds, last = ms();
        else if (ms() - last >= quiet_ms && sys.uart0.rx_wire.empty()) break;
    }
    return ms() - t0;
}

void Unit::run_block() {
    sys.run(steps_per_block_);
    board.run_block();
    sys.glue.dsp_flag = !sys.glue.dsp_flag;
    if (--quad_left_ <= 0) {
        quad_left_ = quad_blocks_;
        encoders();
    }
    if (--pub_left_ <= 0) {
        pub_left_ = 64;   // about every 10 ms of unit time: the editor reads the panel about every 33 ms (kit::Host)
        publish();
    }
}

// ---- front panel
// The chain word the firmware assembles [S]: keys at their bits (1 = pressed), the five encoders'
// quadrature pairs at bits 22+2i, 23+2i (i = 0 PRESET, 1..4 EDIT D..A).
void Unit::key(int bit, bool down) {
    if (bit < 0 || bit >= 22) return;
    keys_ = down ? keys_ | (1u << bit) : keys_ & ~(1u << bit);
    encoders();
}

void Unit::turn(int encoder, int detents) {
    if (encoder >= 0 && encoder < 5) enc_[size_t(encoder)].pending = std::clamp(enc_[size_t(encoder)].pending + detents, -400, 400);
}

bool Unit::turning() const {
    for (auto& e : enc_)
        if (e.pending || e.phase) return true;
    return false;
}

// One quadrature state per call for each encoder with detents to go: a detent is a whole cycle,
// 00 01 11 10 back to 00, clockwise in that order (the order that counts up on the unit) [E].
void Unit::encoders() {
    static const uint32_t gray[4] = {0, 1, 3, 2};
    uint32_t w = keys_;
    for (size_t i = 0; i < enc_.size(); i++) {
        Enc& e = enc_[i];
        if (e.pending > 0) e.phase = (e.phase + 1) & 3;
        else if (e.pending < 0) e.phase = (e.phase + 3) & 3;
        if (e.pending && e.phase == 0) e.pending += e.pending > 0 ? -1 : 1;
        w |= gray[e.phase] << (22 + 2 * i);
    }
    sys.glue.panel_in = w;
}

void Unit::publish() {
    const auto& L = sys.lcd;
    pub_seq_.fetch_add(1, std::memory_order_acq_rel);   // odd: writing
    for (size_t k = 0; k < pub_lcd_.size(); k++) {
        uint32_t v;
        std::memcpy(&v, &L.ram[0][0][0] + 4 * k, 4);
        pub_lcd_[k].store(v, std::memory_order_relaxed);
    }
    pub_lcd_state_.store(uint32_t(L.on[0]) | uint32_t(L.on[1]) << 1 | uint32_t(L.start[0]) << 8 | uint32_t(L.start[1]) << 16,
                         std::memory_order_relaxed);
    pub_leds_.store(sys.glue.leds, std::memory_order_relaxed);
    pub_seq_.fetch_add(1, std::memory_order_acq_rel);
}

void Unit::panel_view(uint8_t* dots, uint32_t* leds) const {
    vv7::System::Lcd L;
    uint32_t st = 0, ld = 0;
    for (;;) {
        const uint32_t s0 = pub_seq_.load(std::memory_order_acquire);
        if (s0 & 1) continue;
        for (size_t k = 0; k < pub_lcd_.size(); k++) {
            const uint32_t v = pub_lcd_[k].load(std::memory_order_relaxed);
            std::memcpy(&L.ram[0][0][0] + 4 * k, &v, 4);
        }
        st = pub_lcd_state_.load(std::memory_order_relaxed);
        ld = pub_leds_.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (pub_seq_.load(std::memory_order_relaxed) == s0) break;
    }
    L.on[0] = st & 1, L.on[1] = st >> 1 & 1, L.start[0] = uint8_t(st >> 8), L.start[1] = uint8_t(st >> 16);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 128; x++) dots[y * 128 + x] = L.pixel(x, y) ? 1 : 0;
    *leds = ld;
}

bool Unit::program(int engine, int number) {
    if (engine < 0 || engine > 2 || number < 1 || number > 200) return false;
    const int bank = number <= 100 ? 0 : 1, prog = number - 100 * bank;
    const uint8_t ch = uint8_t(midi_channel(engine));
    const uint8_t m[5] = {uint8_t(0xB0 | ch), 0, uint8_t(bank), uint8_t(0xC0 | ch), uint8_t(prog)};
    return midi(m, sizeof m);
}

// Memory records in the flash (the firmware's own layout, read by the firmware at c0002d60 and
// c0002e1c): singles at 0x60000, 25 of 0xa0 bytes per 4 KB sector, name at +0x80, marker CD 'P'
// at +0x9e; combis at 0x5c000, 50 of 0x50 bytes per sector, name at +0x2c, marker CD 'C' at +0x4e.
static std::string record_name(const std::vector<uint8_t>& f, size_t rec, size_t name, size_t marker, char kind) {
    if (rec + marker + 2 > f.size() || f[rec + marker] != 0xCD || f[rec + marker + 1] != uint8_t(kind)) return "";
    std::string s;
    for (size_t i = 0; i < 12; i++) {
        uint8_t c = f[rec + name + i];
        s += c >= 0x20 && c < 0x7F ? char(c) : ' ';
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

std::string Unit::single_name(int n) {
    if (n < 1 || n > 200) return "";
    return record_name(sys.flash, 0x60000 + size_t((n - 1) / 25) * 0x1000 + size_t((n - 1) % 25) * 0xa0, 0x80, 0x9e, 'P');
}

std::string Unit::combi_name(int n) {
    if (n < 1 || n > 200) return "";
    return record_name(sys.flash, 0x5c000 + size_t((n - 1) / 50) * 0x1000 + size_t((n - 1) % 50) * 0x50, 0x2c, 0x4e, 'C');
}

}  // namespace vverb
