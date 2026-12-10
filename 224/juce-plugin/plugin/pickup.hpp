// Soft pickup on the hardware panel, read from the running firmware's RAM
// with no key presses: which of the remote's pots or faders wait, where each
// takes over (UiPanel::pickup: the ghost cap "As the hardware" draws), and
// where it would stand for the program's current value (UiPanel::programAt:
// where "Follow the program" draws it). In that mode a drag first takes the
// slider over (takeOver), as the easy controls' operators do, so the value
// moves from where it is.
//
// Every firmware here has soft pickup: after a program load (on the 224X and
// the LARC also a page change) a pot or fader does nothing until it reaches
// or crosses the stored value. What each one compares, read from the code:
//   224XL (LARC)  87A0 (v8.21): the fader value against the parameter
//                 record's byte (862E: base + 6 * column + slot) as it is
//                 (CMP M). PICKUP 0x3C20 + slot (87C2): 1 live, 2 the fader
//                 above the byte, 4 below it.
//   224X v8.1     8D3F: the pot reading (clamped to the parameter's limit,
//                 8671) against the record byte RECORD + 1 + 6 * column +
//                 slot as it is. LIVE 0x3C0A + 6 * column + slot: bit 7
//                 live, bits 0-6 half the last reading.
//   224 v4.x      099F (v3.2: 0891): the pot's QUANTIZED reading against the
//                 parameter's cell; bit 7 of its pickup byte: live. BASS,
//                 MID, CROSSOVER, TREBLE DECAY: reading / 8; DEPTH: reading
//                 x 72 / 256; DIFFUSION (SHIFT held + DEPTH): reading / 4;
//                 PRE-DELAY: the pot's share of the program's range (the
//                 cell less the program's minimum) at half resolution,
//                 against a byte of its own (v4.x 0x3F70 at 0659, v3.2
//                 0x3F4F at 0545), not the cell.
// So on the LARC and the 224X the pickup point is the stored byte itself. On
// the 224 it is the middle of the readings whose quantized value equals the
// stored one, taken from the catalog's measured stored-byte tables
// (catalogs-extra/stored, tools/measure_stored.cpp: the cell the firmware
// stores for every reading, which is its quantizer); where no reading gives
// the stored value (a program default between two steps), the reading where
// the quantized value crosses it. A slot whose point is not known (an
// unrecognized set, a 224 program without a measured table, a value no
// reading reaches) is not marked.
//
// The program's position is not always the pickup point: the 224X's and the
// LARC's delays (and the LARC's NOTE PITCH) store a converted byte, which the
// pickup compares as it is (on the LARC's PREECHO DELAYS one byte covers
// several milliseconds; the value itself is kept elsewhere), and the 224's
// PRE-DELAY compares a byte of its own. So it is where the easy controls put
// the slider: the scheduler's last reading of the machine (MachineState::
// sliders, from the stored byte and the text the firmware showed or the
// preset's, lexcat::sliderPosition) while the slider's stored byte is still
// the one it read; else, from the byte alone, the measured slider's canonical
// reading (lexcat::readingFor), else the byte within the remote's range.
//
// Taking over sets the one parameter's pickup state to live, the state the
// firmware reaches itself after a crossing: LARC PICKUP = 1, 224X LIVE bit 7,
// 224 pickup byte bit 7 (larc_operator.hpp, panel_operator.hpp,
// panel224_operator.hpp takeOver). The firmware then applies the next fader
// or pot reading through its own handler.
//
// read() and takeOver() do no allocation and no scanning: they run on the
// audio thread (PanelDriver::publish, PanelDriver::service).
#pragma once
#include "ram_reader.hpp"
#include "../editor/ui_interface.hpp"
#include "../source/operator/panel224_layouts.hpp"
#include "../source/params/scheduler.hpp"
#include <algorithm>
#include <cstdint>
#include <vector>

namespace lexplug::pickup {

struct Points {
    uint8_t armed = 0;           // bit n: slot n waits for its pickup point
    uint8_t at[6] = {};          // the pickup point, in the slot's own units
    uint8_t programAt[6] = {};   // the position for the program's current value
};

inline constexpr uint16_t kLarcPickup = 0x3c20;   // larc.js PICKUP
inline constexpr uint16_t kHeadXRecord = 0x3c9a;  // panel.js PANEL.RECORD: identity, then 6 bytes per column
inline constexpr uint16_t kHeadXColumn = 0x3c52;  // panel.js PANEL.COLUMN
inline constexpr uint16_t kHeadXLive = 0x3c0a;    // panel.js PANEL.LIVE
inline constexpr uint16_t kPredelay4 = 0x3f70;    // the 224's PRE-DELAY pickup byte (v4.x)
inline constexpr uint16_t kPredelay32 = 0x3f4f;   // (v3.2)
inline constexpr unsigned kDepthSlot = 4, kPredelaySlot = 5;   // the 224's pots (panel224.js POTS)

// The middle of the readings lo..hi whose level is `target`, else the first
// reading whose level passes it coming from below; -1 if neither. `level(r)`
// is negative for a reading with no level.
template <class Level>
int band(int lo, int hi, int target, Level level) {
    int first = -1, last = -1, cross = -1;
    bool below = false;
    for (int r = lo; r <= hi; r++) {
        const int v = level(r);
        if (v < 0) {
            continue;
        }
        if (v == target) {
            if (first < 0) {
                first = r;
            }
            last = r;
        } else if (v < target) {
            below = true;
        } else if (below && cross < 0) {
            cross = r;
        }
    }
    if (first >= 0) {
        return (first + last + 1) / 2;
    }
    return cross;
}

// Where a slider stands for stored byte `byte`: the measured slider's
// canonical reading, else where its readings cross the byte, else (an
// unmeasured slider, or none given) the byte within lo..hi.
inline int positionFor(const lexcat::Slider *slider, int byte, int lo, int hi) {
    if (slider != nullptr && slider->measured() && size_t(hi) < slider->stored.size()) {
        const int reading = lexcat::readingFor(*slider, byte);
        if (reading >= lo && reading <= hi) {
            return reading;
        }
        const int cross = band(lo, hi, byte, [&](int r) { return int(slider->stored[size_t(r)]); });
        if (cross >= 0) {
            return cross;
        }
    }
    return byte < lo ? lo : (byte > hi ? hi : byte);
}

// The running program, as the RAM and the scheduler have it.
struct Running {
    const lexcat::Catalog *catalog = nullptr;
    const lexcat::Program *program = nullptr;   // null: not known
    int index = -1, variation = 0;
    const lexparams::MachineState *state = nullptr;   // the scheduler's last reading, or null

    Running(Engine &engine, RamReader &reader, const lexparams::MachineState *machine) : catalog(reader.catalog()), state(machine) {
        index = reader.program(engine, variation);
        if (index >= 0) {
            program = &catalog->programs[size_t(index)];
        }
    }
    // The index into program->pages of the page with record column `column`
    // (the LARC, the 224X) or firmware page number `page` (the 224), or -1.
    int pageOfColumn(int column) const {
        return find([&](const lexcat::Page &p) { return p.column == column; });
    }
    int pageNumbered(int page) const {
        return find([&](const lexcat::Page &p) { return p.page == page; });
    }
    // The catalog slider at (page index, slot), with this variation's
    // measured tables, or null.
    const lexcat::Slider *slider(int pageIndex, unsigned slot) const {
        if (program == nullptr || pageIndex < 0 || slot >= program->pages[size_t(pageIndex)].sliders.size()) {
            return nullptr;
        }
        lexcat::SliderRef ref;
        ref.pageIndex = pageIndex;
        ref.page = program->pages[size_t(pageIndex)].page;
        ref.slot = int(slot);
        return &program->measuredSlider(ref, variation);
    }
    // Where the slider at (page index, slot) stands for its stored byte
    // `byte` (see the header).
    int position(int pageIndex, unsigned slot, int byte) const {
        if (program != nullptr && pageIndex >= 0 && state != nullptr && state->program == index &&
            (variation == 0 || state->variation == variation)) {
            const int count = std::min(int(state->sliderCount), int(program->generic.size()));
            for (int k = 0; k < count; k++) {
                const lexcat::SliderRef &ref = program->generic[size_t(k)];
                if (ref.pageIndex == pageIndex && ref.slot == int(slot)) {
                    if (state->stored[k] == byte) {
                        return state->sliders[k];
                    }
                    break;
                }
            }
        }
        return positionFor(slider(pageIndex, slot), byte, catalog->rawMin(), catalog->rawMax());
    }

private:
    template <class Pred>
    int find(Pred pred) const {
        if (program == nullptr) {
            return -1;
        }
        for (size_t i = 0; i < program->pages.size(); i++) {
            if (pred(program->pages[i])) {
                return int(i);
            }
        }
        return -1;
    }
};

inline bool larcWaits(Engine &engine, unsigned slot) {
    const uint8_t state = engine.peek(uint16_t(kLarcPickup + slot));
    return state == 2 || state == 4;   // not live (1), nor a state 87C2 never writes
}

inline Points readLarc(Engine &engine, RamReader &reader, const Running &running) {
    Points out;
    const unsigned column = engine.peek(reader.columnByte());
    const int page = running.pageOfColumn(int(column));
    for (unsigned slot = 0; slot < 6; slot++) {
        if (!larcWaits(engine, slot)) {
            continue;
        }
        const uint8_t byte = engine.peek(uint16_t(reader.recordBase() + 6 * column + slot));
        out.armed = uint8_t(out.armed | 1u << slot);
        out.at[slot] = byte;
        out.programAt[slot] = uint8_t(running.position(page, slot, byte));
    }
    return out;
}

inline Points readHead224X(Engine &engine, const Running &running) {
    Points out;
    const unsigned column = engine.peek(kHeadXColumn);
    const int page = running.pageOfColumn(int(column));
    for (unsigned slot = 0; slot < 6; slot++) {
        const unsigned index = 6 * column + slot;
        if ((engine.peek(uint16_t(kHeadXLive + index)) & 0x80) != 0) {
            continue;
        }
        const uint8_t byte = engine.peek(uint16_t(kHeadXRecord + 1 + index));
        out.armed = uint8_t(out.armed | 1u << slot);
        out.at[slot] = byte;
        out.programAt[slot] = uint8_t(running.position(page, slot, byte));
    }
    return out;
}

// The 224's parameter on pot `slot` now (null: none with a pickup), and its
// firmware page. The firmware's copy of bank 1 (SHIFT = bit 3, 0 = held):
// with SHIFT held the DEPTH pot is DIFFUSION (05F0) and PRE-DELAY sets hidden
// rates, which have no pickup (0633).
inline const op::Panel224Parameter *parameter224(Engine &engine, const RamReader &reader, unsigned slot, int &page) {
    const op::Panel224Layout &L = reader.v32() ? op::LAYOUT_V32 : op::LAYOUT_V4;
    const bool shift = L.has_diffusion && (engine.peek(uint16_t(L.SCAN + 1)) & 0x08) == 0;
    page = 1;
    if (shift && slot == kDepthSlot) {
        page = 2;
        return &L.diffusion;
    }
    if (shift && slot == kPredelaySlot) {
        return nullptr;
    }
    return &L.pots[slot];
}

inline Points readHead224(Engine &engine, const RamReader &reader, const Running &running) {
    Points out;
    if (running.program == nullptr) {
        return out;
    }
    const int lo = running.catalog->rawMin(), hi = running.catalog->rawMax();
    for (unsigned slot = 0; slot < 6; slot++) {
        int page = 1;
        const op::Panel224Parameter *p = parameter224(engine, reader, slot, page);
        if (p == nullptr || (engine.peek(p->pickup) & 0x80) != 0) {
            continue;
        }
        const int pageIndex = running.pageNumbered(page);
        const lexcat::Slider *slider = running.slider(pageIndex, slot);
        if (slider == nullptr || !slider->measured() || size_t(hi) >= slider->stored.size()) {
            continue;
        }
        const std::vector<int16_t> &stored = slider->stored;
        int at = -1;
        if (page == 1 && slot == kPredelaySlot) {
            const int minimum = stored[size_t(lo)];
            const int target = engine.peek(reader.v32() ? kPredelay32 : kPredelay4);
            at = band(lo, hi, target, [&](int r) { return stored[size_t(r)] < 0 ? -1 : (stored[size_t(r)] - minimum) >> 1; });
        } else {
            const int target = engine.peek(p->cell);
            at = band(lo, hi, target, [&](int r) { return int(stored[size_t(r)]); });
        }
        if (at >= 0) {
            out.armed = uint8_t(out.armed | 1u << slot);
            out.at[slot] = uint8_t(at);
            out.programAt[slot] = uint8_t(running.position(pageIndex, slot, engine.peek(p->cell)));
        }
    }
    return out;
}

// Whether `remote` is the one the recognized set's catalog names (a remote
// shown for an unrecognized set has no known pickup).
inline bool known(const RamReader &reader, lexui::UiRemote remote) {
    const lexcat::Catalog *catalog = reader.catalog();
    if (catalog == nullptr || !reader.found()) {
        return false;
    }
    switch (remote) {
        case lexui::UiRemote::Larc: return catalog->remote == lexcat::Remote::Larc;
        case lexui::UiRemote::Head224X: return catalog->remote == lexcat::Remote::Panel;
        case lexui::UiRemote::Head224: return catalog->remote == lexcat::Remote::Panel224;
        case lexui::UiRemote::None: break;
    }
    return false;
}

// The waiting sliders of the remote shown, for a recognized set (else none).
// `machine`: the scheduler's last reading of the machine, or null.
inline Points read(Engine &engine, RamReader &reader, lexui::UiRemote remote, const lexparams::MachineState *machine) {
    if (!known(reader, remote)) {
        return {};
    }
    const Running running(engine, reader, machine);
    switch (remote) {
        case lexui::UiRemote::Larc: return readLarc(engine, reader, running);
        case lexui::UiRemote::Head224X: return readHead224X(engine, running);
        case lexui::UiRemote::Head224: return readHead224(engine, reader, running);
        case lexui::UiRemote::None: break;
    }
    return {};
}

// Take slot `slot` over: make the parameter it edits now live, without
// changing it, before its next fader or pot reading reaches the firmware.
// Nothing for an unrecognized set, a live slot, or a 224 pot with no pickup
// (PRE-DELAY with SHIFT held).
inline void takeOver(Engine &engine, const RamReader &reader, lexui::UiRemote remote, unsigned slot) {
    if (slot >= 6 || !known(reader, remote)) {
        return;
    }
    switch (remote) {
        case lexui::UiRemote::Larc:
            if (larcWaits(engine, slot)) {
                engine.poke(uint16_t(kLarcPickup + slot), 1);
            }
            break;
        case lexui::UiRemote::Head224X: {
            const auto live = uint16_t(kHeadXLive + 6 * engine.peek(kHeadXColumn) + slot);
            engine.poke(live, uint8_t(engine.peek(live) | 0x80));
            break;
        }
        case lexui::UiRemote::Head224: {
            int page = 1;
            if (const op::Panel224Parameter *p = parameter224(engine, reader, slot, page)) {
                engine.poke(p->pickup, uint8_t(engine.peek(p->pickup) | 0x80));
            }
            break;
        }
        case lexui::UiRemote::None:
            break;
    }
}

}  // namespace lexplug::pickup
