// sharc_board.hpp -- the hardware around the ADSP-21161 core in the REV2496 DSP section, as the
// research project's reference harness models it (see ../SOURCE.md):
//
//   SPORT0 A/B RX, SPORT1 A/B TX   chained DMA through TCBs in internal memory; one I2S frame
//                                  (2 words per channel) moves per read of the SPORT0-A DMA
//                                  count register C0A while audio runs ("infinitely fast DSP")
//   EP DMA 10 / 11                 chained, PMODE4 32-bit, internal <-> SDRAM, run to completion
//                                  at the instant the chain pointer (CPEP0 / CPEP1) is written
//   SDRAM                          1M x 32 words at 0x4000000, addresses modulo 1M for DMA
//   SPI                            slave: a host word is delivered as an SPI-receive interrupt
//                                  (vector 0x40040) at a block boundary
//   host-port boot                 the loader-format boot stream the ARM sends at power-on
//
// Nothing here knows the program: the block boundary is found at run time (see Board::boot and
// the notes), and every IOP register the program touches must be in the modelled list or the
// run stops with the register's address.
#pragma once
#include "sharc.hpp"
#include <array>
#include <map>
#include <string>
#include <vector>

namespace sh {

constexpr uint32_t SDRAM_BASE = 0x4000000u;
constexpr uint32_t SDRAM_WORDS = 0x100000u;
constexpr uint32_t NO_PC = 0xFFFFFFFFu;

struct DmaChan {
    uint32_t ii = 0, im = 0, cp = 0, gp = 0;
    int64_t c = 0;
    bool active = false, tx = false;
    uint64_t words = 0;
};

class Board : public Bus {
public:
    Board();
    Core core;
    std::vector<uint32_t> sdram;

    // ---- starting points
    // host-port boot: loader stream at `offset` of `image` (ADI 2116x loader format), then run
    // from reset to the first arrival at the block boundary
    void load_boot_stream(const std::vector<uint8_t>& image, size_t offset);
    void boot(uint64_t max_steps = 50'000'000);

    // ---- host interface
    // SPI words from the host, delivered as SPI-receive interrupts at the next block boundaries,
    // spi_per_block at most per block. A fixed ring: push() never allocates.
    struct SpiQueue {
        static constexpr size_t N = 1 << 14;
        std::array<uint32_t, N> w{};
        size_t head = 0, n = 0;
        bool empty() const { return n == 0; }
        size_t size() const { return n; }
        bool push(uint32_t v) { if (n == N) return false; w[(head + n++) % N] = v; return true; }
        uint32_t pop() { uint32_t v = w[head]; head = (head + 1) % N; --n; return v; }
        void clear() { head = n = 0; }
    } spi_q;
    int spi_per_block = 8;
    uint32_t spi_tx = 0;              // the last value the program wrote to SPITX (what the host reads back)
    uint64_t spi_tx_count = 0;

    // ---- audio, one block at a time (fixed buffers: nothing allocates)
    // The caller puts in_n frames in in_a / in_b (frames past in_n read as 0) and sets in_pos =
    // out_n = 0; run_block() moves one frame per C0A read, in_a/in_b -> SPORT0 RX, SPORT1 TX ->
    // out_a/out_b, and leaves out_n frames there.
    static constexpr size_t IO_FRAMES = 1024;
    std::array<std::array<uint32_t, 2>, IO_FRAMES> in_a{}, in_b{}, out_a{}, out_b{};
    size_t in_n = 0, in_pos = 0, out_n = 0;

    void run_block();

    int64_t block = 0;
    uint64_t frames = 0;
    uint32_t top = NO_PC;             // block boundary (start of the segment of the first C0A poll)
    bool audio_running = false;
    uint64_t max_block_steps = 4'000'000;
    std::vector<std::string> log;     // boundary (re)discoveries etc.

    // ---- Bus
    uint32_t iop_read(uint32_t a) override;
    void iop_write(uint32_t a, uint32_t v) override;
    uint32_t* ext_word(uint32_t a) override;

    // EP DMA statistics (diagnostics)
    uint64_t ep_tcbs = 0, ep_words = 0;
    uint64_t ep_outside = 0;          // TCBs whose external index was outside SDRAM (SOURCE.md A6)
    // IOP access statistics (diagnostics)
    std::map<uint32_t, uint64_t> iop_reads, iop_writes;
    bool iop_survey = false;          // accept any IOP register (plain storage) and count it

    // state access for comparisons
    std::map<uint32_t, uint32_t> iop_regs() const;   // the nonzero IOP registers
    const DmaChan& sport_chan(int k) const { return ch_[k]; }
    uint32_t spi_rx() const { return spi_rx_; }

private:
    std::vector<uint32_t> regs_;      // IOP register a (< 0x20000) as plain storage; never written = 0
    DmaChan ch_[4];                   // RX0A RX0B TX1A TX1B
    uint32_t spi_rx_ = 0;
    bool c0a_seen_ = false;           // first C0A read of the current block seen
    int discover_ = 0;                // 1: boot discovery run (stop at the first C0A read)
    void sport_enabled(int k, bool& en, bool& chain);
    void tcb_load(DmaChan& ch);
    uint32_t ep_chain(int chan, uint32_t cp);
    void frame();
    void service_block_start();
    void reset_to_boot();
    std::vector<uint8_t> image_;
    size_t image_off_ = 0;
};

const char* iop_name(uint32_t a);   // nullptr if the register is not modelled

} // namespace sh
