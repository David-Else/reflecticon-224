// Korg DVP-1, the whole unit (see dvp1.hpp).
#include "dvp1.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace dvp1 {

// ------------------------------------------------------------------------------------------
// logging
void Unit::log_line(const char *fmt, ...)
{
    if (!log) return;
    char buf[1024];
    int k = std::snprintf(buf, sizeof buf, "%10.3f ms  ", t_us / 1000.0);
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf + k, sizeof buf - size_t(k), fmt, ap);
    va_end(ap);
    log(buf);
}

void Unit::log_raw(const char *fmt, ...)
{
    if (!log) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log(buf);
}

// ------------------------------------------------------------------------------------------
// DSP side
void Dsp::prog_write(uint16_t a, uint16_t d)
{
    a &= 0xFFF;
    // UG 2.8.3: TBLW to words 0-7 also drives the port strobes unless the board decodes them;
    // the DVP-1's loader skips words 4-7 (host 0692), a hint that they alias the ports.
    if (a < 8 && unit->log_dsp_ports)
        unit->log_line("DSP%d TBLW to word %X = %04X (aliases port %d on an undecoded board)\n", idx + 1, a, d, a);
    pram[a] = d;
    if (mcmp) { // written by the mask-ROM loader
        if (record_boot) boot_writes.push_back({a, d});
        boot_last_tblw_us = unit->t_us;
    }
}

uint16_t Dsp::port_in(int pa)
{
    port_counts[0x10 + pa]++;
    switch (pa) {
    case 4: return unit->adc_latch;            // ADC sample [ADC]
    case 5: return unit->pa5_latch[idx ^ 1];    // [PA5]: the other DSP's OUT PA5
    case 7: {                                   // host mailbox [MBOX]
        uint8_t b = mb_byte;
        if (mcmp && mb_full) boot_max_lat_us = std::max(boot_max_lat_us, unit->t_us - mb_write_us);
        mb_full = false;
        return b;                               // upper byte: not driven, the code masks it
    }
    default:
        if (unit->log_dsp_ports) unit->log_line("DSP%d IN PA%d (unknown)\n", idx + 1, pa);
        return 0;
    }
}

void Dsp::port_out(int pa, uint16_t d)
{
    port_counts[0x20 + pa]++;
    switch (pa) {
    case 4: dac = d; break;                     // DAC (DSP 1 only in the code)
    case 5: // [PA5]: DSP 2 sends its voices' sample (OUT 78h at 331), DSP 1 its block flag (OUT 12h)
        if (idx == 0 && pa5_out != d && unit->log_dsp_ports) unit->log_line("DSP1 OUT PA5 = %04X\n", d);
        unit->pa5_latch[idx] = d;
        pa5_out = d;
        break;
    case 7: {                                    // request latch [REQ]: D15
        bool r = d & 0x8000;
        if (r != req) {
            req = r;
            unit->update_int2();
        }
        break;
    }
    default:
        if (unit->log_dsp_ports) unit->log_line("DSP%d OUT PA%d = %04X (unknown)\n", idx + 1, pa, d);
        break;
    }
}

void Dsp::mailbox_write(uint8_t b)
{
    Unit &u = *unit;
    if (state == BOOT) {
        boot_b[boot_n++] = b;
        if (boot_n == 4) {
            uint16_t a = uint16_t(boot_b[0] | (boot_b[1] << 8)) & 0xFFF;
            uint16_t d = uint16_t(boot_b[2] | (boot_b[3] << 8));
            pram[a] = d;
            if (record_boot) boot_writes.push_back({a, d});
            boot_n = 0;
        }
        return;
    }
    if (state == RUN && mcmp) {                  // the mask-ROM loader reads it with IN PA7
        if (mb_full) {
            boot_overruns++;
            if (boot_overruns <= 5) u.log_line("DSP%d boot: mailbox overrun, %02X replaces unread %02X\n", idx + 1, b, mb_byte);
        }
        if (boot_last_write_us >= 0) boot_min_gap_us = std::min(boot_min_gap_us, u.t_us - boot_last_write_us);
        boot_last_write_us = mb_write_us = u.t_us;
        boot_bytes++;
        mb_byte = b;
        mb_full = true;
        return;
    }
    if (state == RUN) {
        if (mb_full && u.log_packets)
            u.log_line("DSP%d mailbox overrun: %02X replaces unread %02X\n", idx + 1, b, mb_byte);
        mb_byte = b;
        mb_full = true;
        uint8_t *p = u.cur_packet[idx];
        p[u.cur_packet_n[idx]++] = b;
        if (u.cur_packet_n[idx] == 10) {
            bool changed = std::memcmp(p, u.last_packet[idx], 10) != 0;
            u.packet_count[idx]++;
            if (u.t_us >= u.stats_from_us) {
                if (u.pkt_first_us[idx] < 0) u.pkt_first_us[idx] = u.t_us;
                else u.pkt_window_count[idx]++;
                u.pkt_last_us[idx] = u.t_us;
            }
            if (u.log_packets && changed && u.log) {
                u.log_line("PKT DSP%d #%d:", idx + 1, u.packet_count[idx]);
                for (int k = 0; k < 10; k++) u.log_raw(" %02X", p[k]);
                u.log_raw("\n");
            }
            std::memcpy(u.last_packet[idx], p, 10);
            u.cur_packet_n[idx] = 0;
        }
        return;
    }
    u.log_line("DSP%d mailbox write %02X while in reset\n", idx + 1, b);
}

// ------------------------------------------------------------------------------------------
// host side
Unit::Unit()
{
    dsp[0].unit = this; dsp[0].idx = 0;
    dsp[1].unit = this; dsp[1].idx = 1;
    host.set_bus(this);
    host.set_internal_rom(nullptr); // MAME driver: mode pins pulled up, external ROM
    host.pa_in_cb() = [this]() -> u8 { return keys[pb_last & 3]; };
    host.pb_in_cb() = [this]() -> u8 { return pb_in(); };
    host.pb_out_cb() = [this](u8) { pb_write(host.pb_out()); };
    for (int i = 0; i < 8; i++)
        host.an_func(i) = [this, i]() -> u8 { return pots[i]; };
    host.to_func() = [this](int st) {
        if (clock_co1 && to_prev == 1 && st == 0) ecnt_tick();
        to_prev = st;
    };
}

bool Unit::set_rom(const uint8_t *data, size_t n)
{
    if (n != size_t(kRomSize)) return false;
    std::memcpy(rom, data, n);
    return true;
}

bool Unit::power_on()
{
    if (dsp_stub) boot_rom = false; // stub DSPs execute nothing
    int words = 0;
    for (auto &x : dsp) words = build_mask_rom(x.rom, boot_pad);
    if (words > 0x5F4) return false;
    host.reset();
    return true;
}

// host bus (MAME driver main_map)
u8 Unit::read(u16 a)
{
    if (a < 0x8000) return rom[a];
    if (a < 0xA000) return ram[a & 0x7FF];
    return 0xFF; // writes only above (LEDs, DSP mailboxes); open bus is a guess
}

void Unit::write(u16 a, u8 d)
{
    if (a >= 0x8000 && a < 0xA000) {
        int r = 0x8000 | (a & 0x7FF);
        if (r >= hw_lo && r <= hw_hi && ram[a & 0x7FF] != d) log_line("HOSTWR %04X <- %02X (pc %04X)\n", r, d, host.ppc());
        ram[a & 0x7FF] = d;
        return;
    }
    if (a >= 0xA000 && a < 0xC000) { // LED latches: A0-A7 select groups
        uint8_t off = a & 0xFF;
        if (leds[off] != d && log_leds) log_line("LED %02X <- %02X\n", off, d);
        leds[off] = d;
        return;
    }
    if (a >= 0xC000 && a < 0xE000) {
        // MAME driver: A9 = 0 selects DSP 1, A8 = 0 selects DSP 2 (0xC100 -> DSP 1, 0xC200 -> DSP 2)
        if (!(a & 0x200)) dsp[0].mailbox_write(d);
        if (!(a & 0x100)) dsp[1].mailbox_write(d);
        return;
    }
    log_line("host write to unmapped %04X <- %02X (pc %04X)\n", a, d, host.ppc());
}

u8 Unit::pb_in()
{
    u8 v = 0xFF;
    // PB3 BUSY: 1 = the host may write [BUSY]: low while either mailbox holds an unread byte
    bool busy = false;
    for (auto &x : dsp) if (x.state == Dsp::RUN && x.mb_full) busy = true;
    if (busy) v &= ~0x08;
    if (dsp[0].req) v &= ~0x40; // PB6 = DSP 1 request, active low (host code 02DE)
    if (dsp[1].req) v &= ~0x80; // PB7 = DSP 2 request, active low (host code 02E3)
    return v;
}

void Unit::update_int2()
{
    // [INT2]: the two request lines are wire-ORed onto INT2 (falling edge, MKL 0xED)
    bool lvl = dsp[0].req || dsp[1].req;
    if (lvl != int2_level) {
        int2_level = lvl;
        host.set_input_line(UPD7810_INTF2, lvl ? ASSERT_LINE : CLEAR_LINE);
    }
}

void Unit::pb_write(u8 v)
{
    u8 old = pb_last;
    pb_last = v;
    // PB4 = DSP RES (1 = held in reset), PB5 = ROM/RAM (1 = boot loader) (host 06B4/06BE)
    if ((v & 0x10) && !(old & 0x10)) {
        for (auto &x : dsp) {
            if (x.mcmp && x.state == Dsp::RUN && x.boot_bytes) x.boot_reset_gap_us = t_us - x.mb_write_us;
            x.state = Dsp::RESET;
        }
    }
    if (!(v & 0x10) && (old & 0x10)) {
        bool boot = v & 0x20;
        for (auto &x : dsp) {
            if (boot && boot_rom && !dsp_stub) {
                // reset released with MC/MP high: the M10 runs its mask ROM from word 0
                x.state = Dsp::RUN;
                x.mcmp = true;
                x.cpu.reset();
                x.mb_full = false;
                x.req = false;
                x.budget = 0;
                x.boot_writes.clear();
                x.boot_bytes = x.boot_overruns = 0;
                x.boot_last_write_us = -1;
                x.boot_min_gap_us = 1e9;
                x.boot_max_lat_us = 0;
                x.boot_last_tblw_us = x.boot_reset_gap_us = -1;
            } else if (boot) {
                x.state = Dsp::BOOT;
                x.boot_n = 0;
                x.boot_writes.clear();
            } else {
                x.mcmp = false;
                x.state = Dsp::RUN;
                x.cpu.reset();
                x.mb_full = false;
                x.req = false;
                x.budget = 0;
            }
        }
        if (!boot) end_boot_session();
        update_int2();
        log_line("DSPs %s (PB=%02X)\n", boot ? "-> boot loader" : "-> run from RAM", v);
    } else if (!(v & 0x10) && ((v ^ old) & 0x20) && boot_rom) {
        // MC/MP changed while the DSPs run: the memory map follows the pin (UG 2.5.1)
        for (auto &x : dsp) x.mcmp = v & 0x20;
        log_line("MC/MP (PB5) = %d while the DSPs run\n", (v >> 5) & 1);
    }
    if ((v ^ old) & 0x04) log_line("MUTE (PB2) = %d\n", (v >> 2) & 1);
}

// Where in the ROM does a run of words come from? Greedy: the longest big-endian (image layout)
// or little-endian match starting at w[0]; returns its length in words (0 = no 4-word match).
size_t Unit::match_rom(const std::vector<uint16_t> &w, size_t i0, size_t &off_out, bool &le_out) const
{
    size_t best = 0;
    size_t n = std::min<size_t>(w.size() - i0, 4);
    const size_t rn = size_t(kRomSize);
    for (int le = 0; le < 2; le++)
        for (size_t off = 0; off + 2 * n <= rn; off++) {
            size_t m = 0;
            while (i0 + m < w.size() && off + 2 * m + 1 < rn) {
                uint16_t r = le ? uint16_t(rom[off + 2 * m] | (rom[off + 2 * m + 1] << 8))
                                : uint16_t((rom[off + 2 * m] << 8) | rom[off + 2 * m + 1]);
                if (r != w[i0 + m]) break;
                m++;
            }
            if (m >= n && m > best) { best = m; off_out = off; le_out = le; }
        }
    return best;
}

void Unit::end_boot_session()
{
    for (auto &x : dsp) {
        if (x.boot_writes.empty()) continue;
        if (!log) { x.boot_writes.clear(); continue; }
        log_line("LOAD DSP%d: %zu words\n", x.idx + 1, x.boot_writes.size());
        if (boot_rom && x.boot_bytes)
            log_raw("             DSP%d mask-ROM loader: %d bytes, shortest host gap %.0f us, longest wait for IN %.0f us, overruns %d\n",
                    x.idx + 1, x.boot_bytes, x.boot_min_gap_us, x.boot_max_lat_us, x.boot_overruns);
        if (boot_rom && x.boot_bytes && x.boot_reset_gap_us >= 0)
            log_raw("             DSP%d last host byte -> last TBLW %.0f us, -> reset (PB4) %.0f us%s\n",
                    x.idx + 1, x.boot_last_tblw_us - x.mb_write_us, x.boot_reset_gap_us,
                    x.boot_last_tblw_us < x.mb_write_us ? " (last word lost)" : "");
        // split into runs of consecutive addresses
        size_t i = 0;
        auto &bw = x.boot_writes;
        while (i < bw.size()) {
            size_t j = i + 1;
            while (j < bw.size() && bw[j].first == bw[j - 1].first + 1) j++;
            std::vector<uint16_t> words;
            for (size_t k = i; k < j; k++) words.push_back(bw[k].second);
            if (j - i <= 3) {
                log_raw("             DSP%d %03X", x.idx + 1, bw[i].first);
                if (j - i > 1) log_raw("-%03X", bw[j - 1].first);
                log_raw(" =");
                for (size_t k = i; k < j; k++) log_raw(" %04X", bw[k].second);
                log_raw("\n");
            } else {
                size_t k = 0;
                while (k < words.size()) {
                    size_t off = 0; bool le = false;
                    size_t m = words.size() - k >= 4 ? match_rom(words, k, off, le) : 0;
                    if (m) {
                        log_raw("             DSP%d %03X-%03X (%zu words) = ROM %04zX-%04zX %s\n", x.idx + 1,
                                bw[i + k].first, bw[i + k + m - 1].first, m, off, off + 2 * m - 1,
                                le ? "little-endian" : "big-endian");
                        k += m;
                    } else {
                        log_raw("             DSP%d %03X = %04X (not in ROM)\n", x.idx + 1, bw[i + k].first, words[k]);
                        k++;
                    }
                }
            }
            i = j;
        }
        x.boot_writes.clear();
    }
}

void Unit::ecnt_tick()
{
    ecnt = (ecnt + 1) & 0xFFFF;
    if (ecnt == ETM0_FW || ecnt == ETM1_FW) {
        co1_level ^= 1;
        if (co1_level == 0) { // TMS32010 INT is falling-edge (UG 2.10); which CO1 edge is used is not known
            if (co1_first_us < 0) co1_first_us = t_us;
            else co1_samples++;
            co1_last_us = t_us;
            do_sample();
        }
    }
    if (ecnt == ETM1_FW) ecnt = 0;
}

// one sample period: ADC latched, DAC read, interrupt edge to both running DSPs
void Unit::do_sample()
{
    sample_n++;
    double x = 0;
    if (in_buf_) x = in_k_ < buf_n_ ? double(in_buf_[in_k_++]) : 0.0;
    else if (input) x = input();
    x = x > 1 ? 1 : (x < -1 ? -1 : x);
    int v = int(std::lround(x * adc_fullscale / 16)) * 16;
    adc_latch = uint16_t(int16_t(v));
    // [DAC]: offset binary (DSP 1 adds 8000h to every output word at 2C3)
    int16_t d = int16_t(dac_offset_binary ? uint16_t(dsp[0].dac ^ 0x8000) : dsp[0].dac);
    // process() honours MUTE (PB2, "MUTE" on KLM-1001): the firmware holds it from 6 ms after
    // power-on until both DSPs have their first program (about 2.16 s); before that the DAC
    // holds whatever it powered up with (here 0000 = full-scale negative).
    if (out_buf_) { if (out_k_ < buf_n_) out_buf_[out_k_++] = muted() ? 0.0f : float(d) / 32768.0f; }
    else if (output) output(d, int16_t(v));
    for (auto &x2 : dsp)
        if (x2.state == Dsp::RUN && !x2.mcmp && !dsp_stub) x2.cpu.int_edge(); // INTM is set during boot anyway
}

void Unit::step_slice()
{
    // 1 us slice: 4 host states, 5 DSP cycles
    const double SLICE = 1.0;
    host.run(int(kHostState * SLICE / 1e6 + 0.5));

    // sample clock: CO1 (default, from the host's timer above), or a fixed rate
    if (!clock_co1 && t_us >= next_sample_us) {
        next_sample_us += 1e6 / fs;
        do_sample();
    }
    if (!dsp_stub) {
        for (auto &x : dsp) {
            if (x.state != Dsp::RUN) continue;
            x.budget += kDspCycle * SLICE / 1e6;
            while (x.budget > 0) x.budget -= x.cpu.step();
        }
    } else {
        // stub DSPs: request a packet every stub_req_period_us and swallow the bytes at once
        for (int i = 0; i < 2; i++) {
            auto &x = dsp[i];
            if (x.state != Dsp::RUN) continue;
            if (x.mb_full) x.mb_full = false;
            if (t_us >= stub_next[i]) {
                stub_next[i] = t_us + stub_req_period_us;
                x.req = true;
                update_int2();
            }
            if (x.req && cur_packet_n[i] > 0) { // first byte taken: drop the request (like 0C0)
                x.req = false;
                update_int2();
            }
        }
    }
    // MIDI in, one byte per 320 us (31 250 baud, 10 bits)
    if (midi_head_ != midi_tail_ && t_us >= midi_next_us_) {
        host.sio_rx_byte(midi_q_[midi_tail_]);
        midi_tail_ = (midi_tail_ + 1) % sizeof midi_q_;
        midi_next_us_ = t_us + 320;
    }
    if (slice_hook) slice_hook();
    t_us += SLICE;
}

void Unit::run_us(double us)
{
    double end = t_us + us;
    while (t_us < end) step_slice();
}

void Unit::process(const float *in, float *out, int n)
{
    in_buf_ = in;
    out_buf_ = out;
    buf_n_ = n;
    in_k_ = out_k_ = 0;
    // CO1 is exactly one sample per 46 slices once the firmware's timer runs, so a run of 46 n
    // slices holds n sample periods.
    run_us(kSamplePeriodUs * n);
    while (out_k_ < n) out[out_k_++] = 0.0f;
    in_buf_ = nullptr;
    out_buf_ = nullptr;
}

void Unit::midi_in(uint8_t b)
{
    unsigned next = (midi_head_ + 1) % sizeof midi_q_;
    if (next == midi_tail_) return; // full: drop (4 K bytes is ~1.3 s of MIDI at full rate)
    midi_q_[midi_head_] = b;
    midi_head_ = next;
}

void Unit::set_key(int row, int bit, bool down)
{
    if (down) keys[row & 3] &= uint8_t(~(1 << bit));
    else keys[row & 3] |= uint8_t(1 << bit);
}

char Unit::display_char(int digit) const
{
    static const struct { uint8_t s; char c; } t[] = {
        {0x3F,'0'},{0x06,'1'},{0x5B,'2'},{0x4F,'3'},{0x66,'4'},{0x6D,'5'},{0x7D,'6'},{0x07,'7'},{0x27,'7'},
        {0x7F,'8'},{0x6F,'9'},{0x77,'A'},{0x7C,'b'},{0x39,'C'},{0x58,'c'},{0x5E,'d'},{0x79,'E'},{0x71,'F'},
        {0x3D,'G'},{0x76,'H'},{0x74,'h'},{0x30,'I'},{0x1E,'J'},{0x38,'L'},{0x54,'n'},{0x5C,'o'},{0x73,'P'},
        {0x50,'r'},{0x78,'t'},{0x3E,'U'},{0x1C,'u'},{0x6E,'y'},{0x40,'-'},{0x00,' '},{0x08,'_'}};
    uint8_t v = leds[1 << (digit & 7)] & 0x7F;
    for (auto &e : t) if (e.s == v) return e.c;
    return '?';
}

// ------------------------------------------------------------------------------------------
// Reconstructed TMS320M10 mask-ROM loader [H-BOOT]. The ROM is undumped; Korg's service manual
// says "only the program load sequence is masked". This is the smallest loader that fits what
// is known (notes/2026-12-08-0252-dsp-boot-rom-reconstructed.md):
//   - the host sends addr lo, addr hi, data lo, data hi per word, with no count, end marker,
//     checksum or reply, and leaves boot mode itself (PB5 low, reset pulse) (host 064F-06B4);
//   - bytes arrive in the HC374 mailbox on port 7, BIO high = byte waiting, D8-D15 not driven,
//     so each byte is masked with FFh (the RAM programs use the same idiom, 0BD/2E0-2E6);
//   - TBLW writes the external RAM even below word 1536 in microcomputer mode (UG 2.8.3);
//   - reset leaves the data page undefined (UG 2.11), hence LDPK 0.
// The other ~1500 words are unknown; they are left 0000 here and are never reached.
//   000  F900 0004    B     START
//   002  F900 0002    B     002h          ; interrupt vector, never taken (INTM set by reset)
//   004  6E00      START: LDPK  0
//   005  F600 0005  LOOP: BIOZ  $         ; spin while the mailbox is empty
//   007  4700             IN    00h,PA7   ; address low
//   008  F600 0008        BIOZ  $
//   00A  4701             IN    01h,PA7   ; address high
//   00B  F600 000B        BIOZ  $
//   00D  4702             IN    02h,PA7   ; data low
//   00E  F600 000E        BIOZ  $
//   010  4703             IN    03h,PA7   ; data high
//   011  7EFF             LACK  FFh
//   012  7902             AND   02h
//   013  0803             ADD   03h,8
//   014  5004             SACL  04h       ; word = (data low & FFh) + data high << 8
//   015  7EFF             LACK  FFh
//   016  7900             AND   00h
//   017  0801             ADD   01h,8     ; ACC = (address low & FFh) + address high << 8
//   018  7D04             TBLW  04h       ; external program RAM[ACC(11-0)] = word
//   019  F900 0005        B     LOOP
// pad > 0 inserts that many NOPs after each IN (to find the loader speed the host needs).
int build_mask_rom(uint16_t *rom, int pad)
{
    std::fill(rom, rom + 0x600, uint16_t(0));
    int n = 0;
    auto w = [&](int x) { if (n < 0x5F4) rom[n] = uint16_t(x); n++; };
    w(0xF900); w(0x0004);
    w(0xF900); w(0x0002);
    w(0x6E00);
    int loop = n;
    for (int k = 0; k < 4; k++) {
        int here = n;
        w(0xF600); w(here);
        w(0x4700 | k);
        for (int i = 0; i < pad; i++) w(0x7F80);
    }
    w(0x7EFF); w(0x7902); w(0x0803); w(0x5004);
    w(0x7EFF); w(0x7900); w(0x0801);
    w(0x7D04);
    w(0xF900); w(loop);
    return n;
}

const char *const kBoardNotes =
    "Board model. Sources: Korg DVP-1 service manual (KLM-1000/1001 circuit diagrams, circuit\n"
    "descriptions, parts list), NEC uPD78C18 user's manual (timer/event counter), the firmware.\n"
    "Settled [schematic/manual]:\n"
    "  [CLK]  sample clock = host CO1: TO = 500 kHz (timer 1, phi12, TM1 = 1) is tied to CI on\n"
    "         KLM-1001 and is the ADC's SAR clock; ETMM = FEh counts CI and clears at ETM1 = 17h,\n"
    "         so CO1 = 2 us START pulse every 23 counts = 21739.13 Hz ('every 46us', 'A/D\n"
    "         conversion clock (21.7k Hz)' in the manual). Default; --fs HZ replaces it.\n"
    "         Harness simplification: DSP INT at the CO1 edge, not at the ADC's EOC ~26 us later.\n"
    "  [ADC]  12-bit SAR (HD14559B + HD14549B, BA9221/6012 DAC, NJM311, 398 S/H). AD11 goes to\n"
    "         D15 through an HC14 inverter, AD10-AD0 to D14-D4 (two HC367s): 12-bit two's\n"
    "         complement, left-justified. D3-D0 are not driven by the ADC (the harness reads 0).\n"
    "  [DAC]  IR3K16A 16-bit, D15-D0 straight from the DSP bus, written by DSP 1's OUT PA4. The\n"
    "         firmware adds 8000h (2C0-2C4), so the DAC takes offset binary.\n"
    "  [PA5]  two crossed 16-bit latches (HC374 x 4: IC14, 15, 22, 23) between the DSPs.\n"
    "  [MBOX] one HC374 byte latch per DSP (IC11 for DSP 1), clocked by DSPn WR from the host.\n"
    "  [KEYS] PB0/PB1 drive an HC139 that selects the key-matrix row; PA reads it (active low).\n"
    "  [INT2] the DSP request line IRQ (ALS08 of both DSPs' requests) goes to host INT2.\n"
    "  [RES]  PB4 'DSP RES' -> HC367 (KLM-1001 IC8) -> CN1 3 -> HC14 -> RS of both M10s:\n"
    "         PB4 = 1 holds the DSPs in reset.\n"
    "  [MCMP] PB5 'ROM/RAM' -> HC367 -> CN1 4 -> HC14 -> LS04 -> a two-pad link -> MC/MP (pin 3)\n"
    "         of both M10s: PB5 = 1 = microcomputer mode, words 000-5FF from the mask ROM.\n"
    "Read from the schematic, polarity not traced, harness choice kept:\n"
    "  [BIO]  BIO = mailbox full (HC74 set by DSPn WR, synchronised by an ALS74); BIOZ loops\n"
    "         spin while BIO is low, so high = byte ready.\n"
    "  [BUSY] PB3 = 0 while either running DSP's mailbox is full (ALS08 of the two flags).\n"
    "  [REQ]  DSP OUT PA7 latches D15 (HC74 IC6) as the request; PB6/PB7 (INT0/INT1) read it\n"
    "         inverted (host 02DE/02E3 treat 0 as 'requesting').\n"
    "Still guessed:\n"
    "  [BOOT] the M10 mask ROM (undumped) is a reconstructed 27-word loader, run while PB5\n"
    "         holds MC/MP high: poll BIO, IN PA7 four times (addr lo/hi, data lo/hi), mask,\n"
    "         TBLW, loop. Its behaviour is pinned down by the host protocol and the board; its exact\n"
    "         code and the other ~1500 ROM words are not. --boot direct: the older stand-in that\n"
    "         stores the 4 bytes instantly; --boot-pad N slows the loader by N NOPs per byte.\n"
    "  pots on AN0-AN7 default 80h.\n";

} // namespace dvp1
