// The whole REV2496: the ARM control board (arm7/, the vendored SkyEmu ARM7TDMI core in a
// Triscend A7S model) and the ADSP-21161 DSP board (sharc/), joined by the host link the way the
// hardware joins them. Both processors run the user's firmware: the ARM boots from the 512 KB
// flash image, and the SHARC boots from the stream the ARM sends it. No firmware bytes are in
// this source; see SOURCE.md for what is read from where and what is assumed.
//
// Threads: power_on() allocates and takes seconds (control thread). run_block() and midi() never
// allocate (audio thread), except where the JIT translates SHARC code the first time it runs
// (SOURCE.md, "JIT").
#pragma once
#include "arm7/vv_system.hpp"
#include "sharc/sharc_board.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace vverb {

// What the unit reads from the firmware's RAM, by address, to drive it from outside (observation
// only: nothing is written there). These are the v1.2 firmware's (rev2496_1-2.bin); another
// version would need its own, and power_on() refuses values out of range.
struct RamLayout {
    uint32_t rate_index = 0xC02004D8;    // 0..3 = 44.1, 48, 88.2, 96 kHz (the converter clock)
    uint32_t midi_channel[3] = {0xC020079C, 0xC02007A0, 0xC02007A4};   // engine A, engine B, combi
};

// The SHARC end of the host link. Before the SHARC exists it takes the boot stream after each DSP
// reset (ADSP-21161 loader format); once the SHARC runs, every word goes to the SHARC's SPI queue
// and the word shifted back to the ARM is the SHARC's last SPITX value.
class Link : public vv7::LinkSlave {
public:
    sh::Board* board = nullptr;          // set once the SHARC runs
    std::vector<uint32_t> boot;          // the boot stream of the last DSP reset
    bool boot_complete = false;          // a whole stream has arrived since the last reset
    uint64_t write_cmds = 0;             // DSP write commands the ARM has sent (for "quiet")
    uint64_t dropped = 0;                // words the SPI queue had no room for (never expected)

    void dsp_reset();
    uint32_t reply_for_next_word() override;
    void word(uint32_t w) override;

private:
    enum { RUN, BOOT_KERNEL, BOOT_HDR, BOOT_DATA, BOOT_FINAL } st_ = RUN;
    uint32_t n_ = 0, hdr_[3] = {}, left_ = 0;
    int pend_ = 0;                       // 'w': the next word is a write's value; 'r': a read is open
    uint32_t pa_ = 0;
};

class Unit {
public:
    Unit();
    Unit(const Unit&) = delete;
    Unit& operator=(const Unit&) = delete;

    vv7::System sys;
    sh::Board board;
    Link link;
    RamLayout ram;

    // ---- control thread
    // Power on from the flash image and run until the firmware has loaded its power-on settings
    // into the DSP (the link has been quiet for quiet_ms of unit time). jit: translate the SHARC
    // program to native code where the build has a translator (the result is the same either way).
    bool power_on(const std::vector<uint8_t>& flash, bool jit, std::string* err, double quiet_ms = 500,
                  double max_ms = 40000);
    // Run until the link has carried no DSP write for quiet_ms (after a program change, say), at
    // most max_ms. Returns the unit time it ran, in ms.
    double settle(double quiet_ms = 300, double max_ms = 10000);
    bool jit_active() const;             // translated SHARC code is running (built in, on, not refused)

    // ---- either thread (the one running the unit)
    // One DSP block: the ARM runs for the block's time, then the SHARC runs one block (it moves
    // frames_per_block frames from board.in_* to board.out_*), then the DSP flag toggles.
    void run_block();
    // MIDI bytes onto the UART's wire. false: no room (4096 bytes queued).
    bool midi(const uint8_t* bytes, size_t n) { return sys.midi_in(bytes, n); }
    // Bank Select + Program Change on the firmware's own channel for engine A (0), B (1) or the
    // combis (2): number 1..200 as the unit numbers its memories.
    bool program(int engine, int number);
    int midi_channel(int engine) { return int(sys.r32(ram.midi_channel[engine]) & 15); }

    double ms() const { return double(sys.now()) / 16000.0; }   // unit time ([A1]: 16 ARM steps per us)
    int rate_hz() const { return rate_hz_; }
    int frames_per_block() const { return frames_per_block_; }
    uint32_t steps_per_block() const { return steps_per_block_; }

    // ---- the front panel, through the firmware's own panel chain (SOURCE.md)
    // Keys: `bit` is the key's position in the chain as the firmware assembles it (vverbplug's
    // panel names them). Encoders: 0 PRESET, 1-4 EDIT D, C, B, A; detents are queued (+ clockwise)
    // and played as quadrature, one state every 2 ms of unit time. Thread running the unit.
    void key(int bit, bool down);
    void turn(int encoder, int detents);
    bool turning() const;
    // The LCD (128 x 64 dots, 1 = dark) and the LED word, as of the last ~10 ms of unit time.
    // Any thread: a copy published by run_block().
    void panel_view(uint8_t* dots, uint32_t* leds) const;

    // the memories' names, read from the flash as the firmware keeps it (12 characters; "" for an
    // empty memory). single: 1..200; combi: 1..200
    std::string single_name(int n);
    std::string combi_name(int n);

private:
    void encoders();
    void publish();
    struct Enc {
        int pending = 0, phase = 0;
    };
    std::array<Enc, 5> enc_{};
    uint32_t keys_ = 0;
    int quad_blocks_ = 12, quad_left_ = 0, pub_left_ = 0;
    std::atomic<uint32_t> pub_seq_{0};
    std::array<std::atomic<uint32_t>, 2 * 8 * 64 / 4> pub_lcd_{};
    std::atomic<uint32_t> pub_leds_{0}, pub_lcd_state_{0};
    int rate_hz_ = 0, frames_per_block_ = 0;
    uint32_t steps_per_block_ = 0;
    uint32_t last_ctl_ = 0;
};

}  // namespace vverb
