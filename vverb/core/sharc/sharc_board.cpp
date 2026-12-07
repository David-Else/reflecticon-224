// sharc_board.cpp -- see sharc_board.hpp.  The peripheral behaviour is a port of emu/vv_emu.py
// (IOP21161, VVerb) as model/engine/vverb_dsp.cpp has it; register names from def21161.h
// (refs/ADSP-21161_HRM.txt appendix).
#include "sharc_board.hpp"
#include <cstring>

namespace sh {

namespace {
constexpr uint32_t SYSCON = 0x00, C0A = 0x62, SPICTL = 0xB4, SPISTAT = 0xB5, SPITX = 0xB6, SPIRX = 0xB7;
constexpr uint32_t SPCTL0 = 0x1C0, SPCTL1 = 0x1E0, DMAC10 = 0x1C, DMAC11 = 0x1D;
constexpr uint32_t CPEP0 = 0x43, CPEP1 = 0x4B;
constexpr uint32_t CH_BASE[4] = {0x60, 0x80, 0x68, 0x88};   // II0A.. RX0A RX0B TX1A TX1B

struct Named { uint32_t a; const char* n; };
const Named NAMES[] = {
    {0x00, "SYSCON"}, {0x01, "VIRPT"}, {0x02, "EPCON"}, {0x03, "SYSTAT"}, {0x1b, "IOFLAG"},
    {0x1c, "DMAC10"}, {0x1d, "DMAC11"}, {0x1e, "DMAC12"}, {0x1f, "DMAC13"}, {0x37, "DMASTAT"},
    {0xb4, "SPICTL"}, {0xb5, "SPISTAT"}, {0xb6, "SPITX"}, {0xb7, "SPIRX"}, {0xb8, "SDCTL"}, {0xb9, "SDRDIV"},
    {0x1c0, "SPCTL0"}, {0x1c1, "TX0A"}, {0x1c2, "TX0B"}, {0x1c3, "RX0A"}, {0x1c4, "RX0B"}, {0x1c5, "DIV0"}, {0x1c6, "CNT0"},
    {0x1c7, "MR0CS0"}, {0x1c8, "MR0CCS0"}, {0x1c9, "MR0CS1"}, {0x1ca, "MR0CCS1"}, {0x1cb, "MR0CS2"}, {0x1cc, "MR0CCS2"},
    {0x1cd, "MR0CS3"}, {0x1ce, "MR0CCS3"},
    {0x1d0, "SPCTL2"}, {0x1d1, "TX2A"}, {0x1d2, "TX2B"}, {0x1d3, "RX2A"}, {0x1d4, "RX2B"}, {0x1d5, "DIV2"}, {0x1d6, "CNT2"},
    {0x1d7, "MT2CS0"}, {0x1d8, "MT2CCS0"}, {0x1d9, "MT2CS1"}, {0x1da, "MT2CCS1"}, {0x1db, "MT2CS2"}, {0x1dc, "MT2CCS2"},
    {0x1dd, "MT2CS3"}, {0x1de, "MT2CCS3"}, {0x1df, "SP02MCTL"},
    {0x1e0, "SPCTL1"}, {0x1e1, "TX1A"}, {0x1e2, "TX1B"}, {0x1e3, "RX1A"}, {0x1e4, "RX1B"}, {0x1e5, "DIV1"}, {0x1e6, "CNT1"},
    {0x1e7, "MR1CS0"}, {0x1e8, "MR1CCS0"}, {0x1e9, "MR1CS1"}, {0x1ea, "MR1CCS1"}, {0x1eb, "MR1CS2"}, {0x1ec, "MR1CCS2"},
    {0x1ed, "MR1CS3"}, {0x1ee, "MR1CCS3"},
    {0x1f0, "SPCTL3"}, {0x1f1, "TX3A"}, {0x1f2, "TX3B"}, {0x1f3, "RX3A"}, {0x1f4, "RX3B"}, {0x1f5, "DIV3"}, {0x1f6, "CNT3"},
    {0x1f7, "MT3CS0"}, {0x1f8, "MT3CCS0"}, {0x1f9, "MT3CS1"}, {0x1fa, "MT3CCS1"}, {0x1fb, "MT3CS2"}, {0x1fc, "MT3CCS2"},
    {0x1fd, "MT3CS3"}, {0x1fe, "MT3CCS3"}, {0x1ff, "SP13MCTL"},
    {0x60, "II0A"}, {0x61, "IM0A"}, {0x62, "C0A"}, {0x63, "CP0A"}, {0x64, "GP0A"},
    {0x80, "II0B"}, {0x81, "IM0B"}, {0x82, "C0B"}, {0x83, "CP0B"}, {0x84, "GP0B"},
    {0x68, "II1A"}, {0x69, "IM1A"}, {0x6a, "C1A"}, {0x6b, "CP1A"}, {0x6c, "GP1A"},
    {0x88, "II1B"}, {0x89, "IM1B"}, {0x8a, "C1B"}, {0x8b, "CP1B"}, {0x8c, "GP1B"},
    {0x40, "IIEP0"}, {0x41, "IMEP0"}, {0x42, "CEP0"}, {0x43, "CPEP0"}, {0x44, "GPEP0"}, {0x45, "EIEP0"}, {0x46, "EMEP0"}, {0x47, "ECEP0"},
    {0x48, "IIEP1"}, {0x49, "IMEP1"}, {0x4a, "CEP1"}, {0x4b, "CPEP1"}, {0x4c, "GPEP1"}, {0x4d, "EIEP1"}, {0x4e, "EMEP1"}, {0x4f, "ECEP1"},
};

// Registers modelled as plain storage (a write is kept, a read returns it, no side effect),
// as the oracle's IOP21161 treats every register it has no special case for.  Only the ones
// this model has been run against are listed; any other register access stops the run.
// Side effects these registers have on the hardware and that are not modelled: see the notes.
const uint32_t PLAIN[] = {
    SYSCON,                     // IMDW bits refused on write (40-bit data not modelled)
    0x02,                       // EPCON (external port wait states: no timing modelled)
    SPICTL, SPISTAT,            // SPI: delivery is by interrupt at block start (Board::spi_q)
    0xB8, 0xB9,                 // SDCTL, SDRDIV (SDRAM timing / refresh: not modelled)
    DMAC10, DMAC11,             // EP DMA control: read by the chain start
    SPCTL0, SPCTL1,             // SPORT control: read by the SPORT DMA model
    0x1C5, 0x1C6, 0x1E5, 0x1E6, // DIV0 CNT0 DIV1 CNT1 (clock dividers: no timing modelled)
    0x40, 0x41, 0x42, 0x44, 0x45, 0x46, 0x47,   // EP DMA 10 parameter registers
    0x48, 0x49, 0x4A, 0x4C, 0x4D, 0x4E, 0x4F,   // EP DMA 11 parameter registers
};
// Registers whose zero value switches off hardware this model does not have (SPORT2/3, the
// multichannel selects of SPORT0/1): writing 0 is accepted and kept, anything else stops.
bool zero_only(uint32_t a)
{
    return (a >= 0x1D0 && a <= 0x1DF) || (a >= 0x1F0 && a <= 0x1FF) || (a >= 0x1C7 && a <= 0x1CE) ||
           (a >= 0x1E7 && a <= 0x1EE);
}
bool plain(uint32_t a)
{
    for (uint32_t p : PLAIN) if (p == a) return true;
    return false;
}
} // namespace

const char* iop_name(uint32_t a)
{
    for (auto& n : NAMES) if (n.a == a) return n.n;
    return nullptr;
}
static std::string iop_desc(uint32_t a)
{
    const char* n = iop_name(a);
    return hx(a) + (n ? std::string(" (") + n + ")" : std::string(" (no def21161.h name)"));
}

Board::Board() : sdram(SDRAM_WORDS, 0), regs_(0x20000, 0)
{
    core.bus = this;
    ch_[2].tx = ch_[3].tx = true;
}

std::map<uint32_t, uint32_t> Board::iop_regs() const
{
    std::map<uint32_t, uint32_t> m;
    for (uint32_t a = 0; a < regs_.size(); ++a) if (regs_[a]) m[a] = regs_[a];
    return m;
}

uint32_t* Board::ext_word(uint32_t a)
{
    uint32_t i = a - SDRAM_BASE;
    return i < SDRAM_WORDS ? &sdram[i] : nullptr;
}

// ------------------------------------------------------------------ SPORT DMA
void Board::sport_enabled(int k, bool& en, bool& chain)
{
    uint32_t v = regs_[k < 2 ? SPCTL0 : SPCTL1];
    if (k == 0 || k == 2) { en = (v & 0x1) && (v & 0x40000); chain = v & 0x80000; }
    else { en = (v & 0x01000000) && (v & 0x100000); chain = v & 0x200000; }
}

void Board::tcb_load(DmaChan& ch)
{
    uint32_t a = 0x40000 + (ch.cp & 0x3FFFF);
    ch.ii = core.read32(a); ch.im = core.read32(a - 1); ch.c = core.read32(a - 2);
    uint32_t nxt = core.read32(a - 3); ch.gp = core.read32(a - 4);
    ch.cp = nxt;
    ch.active = ch.c != 0;
}

void Board::frame()
{
    const std::array<std::array<uint32_t, 2>, IO_FRAMES>* ins[2] = {&in_a, &in_b};
    std::array<std::array<uint32_t, 2>, IO_FRAMES>* outs[2] = {&out_a, &out_b};
    if (out_n >= IO_FRAMES) core.fail("a block moved more than " + std::to_string(IO_FRAMES) + " frames");
    for (int k = 0; k < 4; ++k) {
        DmaChan& ch = ch_[k];
        bool tx = k >= 2;
        if (tx) (*outs[k - 2])[out_n] = {0u, 0u};
        if (!ch.active) continue;
        for (int j = 0; j < 2; ++j) {
            uint32_t a = ch.ii;
            if (tx) (*outs[k - 2])[out_n][j] = core.read32(a);
            else core.write32(a, in_pos < in_n ? (*ins[k])[in_pos][j] : 0);
            ch.ii += ch.im;
            ch.c -= 1;
            ch.words += 1;
            if (ch.c <= 0) {
                bool en, chain; sport_enabled(k, en, chain);
                if (chain && (ch.cp & 0x3FFFF)) tcb_load(ch);
                else { ch.active = false; break; }
            }
        }
    }
    ++in_pos;
    ++out_n;
    ++frames;
}

// ------------------------------------------------------------------ EP DMA
uint32_t Board::ep_chain(int chan, uint32_t cp)
{
    uint32_t dmac = regs_[DMAC10 + (chan - 10)];
    if (!((dmac & 1) && (dmac & 2))) return cp;          // not enabled + chained: latch CP only
    bool tran = dmac & 4;
    if ((dmac & 0x1C0) != 0x100) core.fail("EP DMA" + std::to_string(chan) + " pack mode " + hx(dmac) + " not modelled (only PMODE4, 32-bit)");
    uint64_t ntcb = 0;
    while (cp & 0x3FFFF) {
        uint32_t a = 0x40000 + (cp & 0x3FFFF);
        uint32_t ii = core.ld(a), im = core.ld(a - 1), c = core.ld(a - 2), nxt = core.ld(a - 3);
        uint32_t ei = core.ld(a - 5), em = core.ld(a - 6), ec = core.ld(a - 7);
        if (c != ec) core.fail("EP DMA TCB " + hx(a) + ": C != EC (packing not modelled)");
        int64_t e0 = (int64_t)ei - SDRAM_BASE;
        if (em == 0) core.fail("EP DMA" + std::to_string(chan) + " TCB " + hx(a) + ": EM 0 not modelled");
        if (!(e0 >= 0 && e0 < SDRAM_WORDS)) {
            // [A6 in ../SOURCE.md] An external index outside the SDRAM's range. The delay programs
            // make one when a tap address borrows below the SDRAM base before their wrap mask:
            // 0x03FFFFF0 AND 0x040FFFFF gives 0x000FFFF0 where 0x040FFFF0 (the line's last word)
            // was meant. What the part does with it is not known here; as for a burst past the top
            // below, the SDRAM is taken to see only its 20 address bits.
            e0 = ei & (SDRAM_WORDS - 1);
            ++ep_outside;
        }
        ++ep_tcbs; ep_words += c;
        // a burst past the top of the 1M-word SDRAM wraps (the part decodes 20 address bits): the
        // words are moved in runs that end where the SDRAM index wraps, in the same order
        uint32_t ek = (uint32_t)e0, es = em % SDRAM_WORDS, ia = ii;
        uint32_t* const fl = core.flat;
        uint32_t* const sd = sdram.data();
        for (uint32_t k = 0; k < c;) {
            uint32_t n = c - k;
            if (es) { uint32_t room = (SDRAM_WORDS - 1 - ek) / es + 1; if (room < n) n = room; }
            for (uint32_t j = 0; j < n; ++j, ia += im, ek += es) {
                uint32_t off = ia - 0x40000u;
                if (!Core::nw_off(off)) core.fail("EP DMA internal address " + hx(ia) + " outside normal-word memory");
                if (tran) sd[ek] = fl[off];
                else { fl[off] = sd[ek]; if (off < core.code_hi) core.invalidate_words(ia, 1); }
            }
            k += n;
            if (ek >= SDRAM_WORDS) ek -= SDRAM_WORDS;
        }
        cp = nxt;
        if (++ntcb > 4096) core.fail("EP DMA runaway chain");
    }
    uint32_t base = 0x40 + 8 * (chan - 10);
    regs_[base + 2] = 0;                                  // CEPx
    regs_[base + 6] = 0;                                  // ECEPx
    return 0;
}

// ------------------------------------------------------------------ IOP registers
uint32_t Board::iop_read(uint32_t a)
{
    if (a == C0A) {
        if (discover_) { top = core.seg_pc; throw Error("discovered"); }
        if (audio_running) {
            if (!c0a_seen_) {
                c0a_seen_ = true;
                if (core.seg_pc != top) {
                    log.push_back("block " + std::to_string(block) + ": block boundary moves " + hx(top) + " -> " + hx(core.seg_pc));
                    top = core.seg_pc;
                    core.stop_at = top;
                    core.t_exit = 1;                  // (a threaded run re-reads stop_at)
                }
            }
            frame();
        }
    }
    for (int k = 0; k < 4; ++k) {
        if (a >= CH_BASE[k] && a < CH_BASE[k] + 5) {
            const DmaChan& ch = ch_[k];
            switch (a - CH_BASE[k]) {
            case 0: return ch.ii;
            case 1: return ch.im;
            case 2: return (uint32_t)ch.c;
            case 3: return ch.cp;
            default: return ch.gp;
            }
        }
    }
    if (a == SPIRX) return spi_rx_;
    if (!plain(a) && a != CPEP0 && a != CPEP1 && a != SPITX) {
        if (!iop_survey) core.fail("read of IOP register " + iop_desc(a) + " not modelled");
        ++iop_reads[a];
    }
    return regs_[a];
}

void Board::iop_write(uint32_t a, uint32_t v)
{
    for (int k = 0; k < 4; ++k) {
        if (a >= CH_BASE[k] && a < CH_BASE[k] + 5) {
            DmaChan& ch = ch_[k];
            switch (a - CH_BASE[k]) {
            case 0: ch.ii = v; break;
            case 1: ch.im = v; break;
            case 2: ch.c = v; break;
            case 3: {
                ch.cp = v;
                bool en, chain; sport_enabled(k, en, chain);
                if (en && chain && (v & 0x3FFFF)) tcb_load(ch);
                break;
            }
            default: ch.gp = v;
            }
            return;
        }
    }
    if (a == CPEP0 || a == CPEP1) v = ep_chain(a == CPEP0 ? 10 : 11, v);
    else if (a == SPITX) { spi_tx = v; ++spi_tx_count; }
    else if (a == SYSCON) {
        if (v & 0x600) core.fail("SYSCON.IMDW set (40-bit data in internal memory) not modelled");
    } else if (zero_only(a) && v == 0) {
        // port / multichannel mode off
    } else if (a == C0A || a == SPIRX || !plain(a)) {
        if (!iop_survey) core.fail("write of IOP register " + iop_desc(a) + " (value " + hx(v) + ") not modelled");
        ++iop_writes[a];
        if (v) log.push_back("survey: write " + iop_desc(a) + " = " + hx(v) + " at pc " + hx(core.cur_pc));
    }
    regs_[a] = v;
}

// ------------------------------------------------------------------ boot
// ADI 2116x loader stream (as emu/vv_emu.py parse_boot_image reads it): a 256-instruction
// loader kernel (384 32-bit words), then records (count, address, tag [, data]) up to tag 0,
// the final record: 256 instructions for 0x40000.. and, in its header, the instruction the
// kernel keeps at 0x40040 while it runs.  The kernel itself is not executed (see the notes):
// the records are placed as it would place them, and execution starts at 0x40005.
void Board::load_boot_stream(const std::vector<uint8_t>& image, size_t offset)
{
    image_ = image;
    image_off_ = offset;
    reset_to_boot();
}

void Board::reset_to_boot()
{
    core.reset();
    std::fill(sdram.begin(), sdram.end(), 0);
    std::fill(regs_.begin(), regs_.end(), 0);
    for (auto& c : ch_) { bool tx = c.tx; c = DmaChan{}; c.tx = tx; }
    spi_rx_ = 0;
    const std::vector<uint8_t>& im = image_;
    size_t off = image_off_;
    auto rd = [&](size_t o) -> uint32_t {
        if (o + 4 > im.size()) throw Error("boot stream truncated at " + hx(o));
        uint32_t v; std::memcpy(&v, &im[o], 4); return v;
    };
    auto unpack48 = [&](size_t o, size_t nwords, std::vector<uint64_t>& out) {
        std::vector<uint8_t> b(nwords * 4);
        for (size_t i = 0; i < nwords; ++i) { uint32_t w = rd(o + 4 * i); std::memcpy(&b[4 * i], &w, 4); }
        for (size_t i = 0; i + 6 <= b.size(); i += 6) {
            uint64_t w = 0;
            for (int k = 5; k >= 0; --k) w = (w << 8) | b[i + k];
            out.push_back(w);
        }
    };
    off += 384 * 4;                                      // loader kernel
    while (true) {
        uint32_t count = rd(off), addr = rd(off + 4), cmd = rd(off + 8);
        off += 12;
        if (cmd == 0) {
            std::vector<uint64_t> fin;
            unpack48(off, 384, fin);
            for (size_t k = 0; k < fin.size(); ++k) core.set_pm48(IVT_BASE + (uint32_t)k, fin[k]);
            core.set_pm48(IVT_BASE + 0x40, ((uint64_t)(addr & 0xFFFF) << 32) | count);
            break;
        }
        bool zero = cmd == 1 || cmd == 2 || cmd == 3 || cmd == 7 || cmd == 8 || cmd == 9 || cmd == 10 ||
                    cmd == 15 || cmd == 17 || cmd > 22;
        if (zero) continue;                              // zero fill: memory starts zeroed
        int width = (cmd == 6 || cmd == 13 || cmd == 14 || cmd == 22) ? 3 : ((cmd == 16 || cmd == 18) ? 2 : 1);
        if (cmd == 14) {
            std::vector<uint64_t> d;
            unpack48(off, (size_t)count * 3, d);
            for (size_t k = 0; k < d.size(); ++k) core.set_pm48(addr + (uint32_t)k, d[k]);
        } else if (cmd == 5 || cmd == 12) {
            for (uint32_t k = 0; k < count; ++k) core.write32(addr + k, rd(off + 4 * k));
        } else {
            throw Error("boot record tag " + std::to_string(cmd) + " not handled");
        }
        off += 4 * (size_t)count * width;
    }
    core.set_pc(IVT_BASE + 5);
    audio_running = false;
}

// Block boundary: the start of the straight-line segment that leads into the program's first
// read of C0A (the main loop's poll of the audio DMA).  Found by running from reset until that
// read, then replaying from reset to the first arrival there (the read itself is mid-instruction).
void Board::boot(uint64_t max_steps)
{
    discover_ = 1;
    try {
        core.chunk_steps = 0;
        core.stop_at = NO_PC;
        core.run(max_steps);
        discover_ = 0;
        throw Error("boot: no C0A read in " + std::to_string(max_steps) + " instructions");
    } catch (const Error& e) {
        if (!discover_) throw;
        discover_ = 0;
    }
    uint64_t n_disc = core.steps;
    reset_to_boot();
    core.chunk_steps = 0;
    core.stop_at = top;
    if (!core.run(n_disc + 1)) throw Error("boot replay did not reach the block boundary " + hx(top));
    log.push_back("boot: block boundary " + hx(top) + " reached after " + std::to_string(core.steps) + " instructions");
    audio_running = true;
    block = 0;
}

// ------------------------------------------------------------------ running
void Board::service_block_start()
{
    int sent = 0;
    while (!spi_q.empty() && sent < spi_per_block) {
        if (core.next_pc() != top) throw Error("SPI delivery away from the block boundary");
        if (!core.can_take_spi()) break;
        spi_rx_ = spi_q.pop();
        core.lrptl |= SPIRI_LAT;
        core.take_spi_interrupt();
        core.chunk_steps = core.steps;
        core.stop_at = top;
        if (!core.run(2000)) throw Error("SPI handler did not return to the block boundary " + hx(top));
        ++sent;
    }
}

void Board::run_block()
{
    c0a_seen_ = false;
    service_block_start();
    // step off the boundary, then run to it again (= one block); TCOUNT reads see the
    // instruction count at the start of each run() chunk, as in the oracle (see the notes)
    core.chunk_steps = core.steps;
    core.stop_at = NO_PC;
    core.run(1);
    core.chunk_steps = core.steps;
    core.stop_at = top;
    if (!core.run(max_block_steps)) throw Error("block " + std::to_string(block) + " did not return to the block boundary " + hx(top));
    ++block;
}

} // namespace sh
