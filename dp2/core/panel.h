// panel.h - DP/2 front panel (keys, LEDs, 2 x 16 LCD) as seen from the main board's 6850 ACIA ($1800/$1801).
//
// An interface model only: the panel controller's ROM is not dumped and there is no DP/2 schematic. It decodes
// what the OS sends and produces what the OS reads. Tags: [V] read from the DP/2 1.02 host code (address given),
// [G] guessed from how the host code uses it. The command set is the one the DP/4 session decoded from the DP/4
// 1.15 OS (ensoniq/dp4/emu/panel.h); the DP/2 OS sends the same codes, so the two models agree. Kept separate
// because the key tables and addresses differ. Round 4 (2026-12-01): $85, $86, $88/$89 and $92 settled from the
// host code; the DP/4 session reached the same decoding from the DP/4 1.15 OS (ensoniq/dp4/emu/panel.h keeps its
// own copy). LEDs 16-31 are the two 7-segment digits as the DP/4 session decoded them (16-23 left, 24-31 right,
// a = 23/31 ... g = 17/25, dp = 16/24): after a cold start the DP/2 lights '5' '0' for the first configuration,
// '5' '1' for the next [V: LED bytes sent]. LED 15 = unit A bypassed, LED 14 = unit B bypassed [M]: a second press
// of a selected unit key (raw 4 A, raw 3 B) sets bit 7 of the unit's flag byte ($51C6 / $5204), the DP/4's bypass
// bit, and lights it; a third press clears both. The other DP/2 LED numbers are not mapped.
// Cross-checked with the DP/4+ keypad/display sheet 4 (401024101 Rev D): a 2 x 16 HD44780-type LCD (LM162B12) and
// 32 LEDs in an 8 x 4 matrix (two 7-segment digits LSEG/RSEG A-DP, bypass, source, unit-select and mode LEDs).
// The LED inventory agrees, but the sheet's matrix numbering is not this protocol's (DP/4 session): the DP/4+
// drives its LEDs directly from its own OS, while the classic DP/4 and the DP/2 put a panel controller behind the
// ACIA, so the byte codes and LED numbers below are that controller's.
//
// Host -> panel (OCF handler $8397 sends one byte per 1 ms tick from the ring $5EFA-$5F19, count in $A9) [V]:
//   $00-$7F   character at the cursor, cursor advances; $00-$0F are the user glyphs [G] (ASCII strings in bank 7)
//   $80       sent once at power-on                                       [V] sent, meaning ?
//   $81, $83  sent after the glyph downloads                              [V] sent, meaning ?
//   $87 nn    cursor to position nn (0-15 line 1, 16-31 line 2)           [G] (string layout)
//   $8C       clear display and home                                      [G]
//   $8D nn    LED nn on; $8E nn off; $8F nn blink                         [G] (DP/4 bit logic)
//   $88 n     save the cursor position in slot n (0-7); no effect on the text   [V usage, G name]
//   $89 n     move the cursor to saved slot n                                   [V usage, G name]
//             The page drawer ($A4DE) sends, per field k: label, <88 k> <88 07> <89 07>, value; after the
//             last field <89 cur> <88 07>. A value change ($AC3F) sends <89 07> and reprints the value, so slot
//             7 is the field being edited and slots 0-6 the fields' positions [V].
//   $85 nn    raw LCD instruction [G strong]: the name editor ($978B) reprints the character under the edit
//             cursor and sends <85 10>; $10 is the HD44780 "cursor left" instruction, which puts the cursor back
//             on that character. Modelled: $10 cursor left, $14 cursor right, $01 clear, $02 home, $80+a address.
//   $86 nn    cursor display: <86 02> when name editing starts ($9716), <86 00> when it ends ($9740, $9C32)
//             [V usage]; bit 1 = cursor on, bit 0 = blink, as in the HD44780 display-control bits [G]
//   $90/$91   start/end of the selected field's value (highlight; sent only when $5D8C = 1) [V usage, G look]
//   $92       sent before a page action runs ($A833, after Write) and at the start of the preset screen
//             ($927D); no effect on the text. Probably edit cursor off               [V usage, G meaning]
//   The OS send routine ($B065) turns $80-$82, $84, $94 and codes above $98 into $00, so through it only
//   $83, $85-$93 and $95-$98 can be sent; $80/$81 go out directly at boot [V].
//   $93 c b0..b7  define 5x8 glyph c                                      [V] format (boot, bank 17 $2F80)
//
// Panel -> host (IRQ1 handler $8610) [V]:
//   one byte per key event: bits 0-3 = raw key code; table $CC67 maps it to key 0-13 (raw 0 and 8 are invalid
//   and trap with SWI 5); bit 7 = 1 posts handler $9F81, 0 posts $A123. Status must show RDRF with bits 4-6 clear.
//   bit 7 = 1 is a press and 0 a release                                  [G]
// Data knob: not on the ACIA. Input capture on P20 (ICF $AA9C) with direction on P21 [V].
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dp2 {

struct Panel {
    char lcd[32];
    uint8_t raw[32];                // the codes behind lcd (user glyphs 0-15 show as '~' in lcd)
    uint8_t glyph[16][8] = {};
    uint32_t led_on = 0, led_blink = 0;
    int cursor = 0;
    int slot[8] = {};               // $88 / $89 saved cursor positions
    uint8_t cursor_mode = 0;        // $86 argument (bit 1 cursor on, bit 0 blink) [G]
    std::vector<uint8_t> unknown;   // command bytes not in the table above (first 64)
    uint64_t bytes_in = 0;
    uint32_t lcd_changes = 0;
    bool logging = false;           // keep every received byte in log (for decoding)
    std::vector<uint8_t> log;

    Panel() { unknown.reserve(64); clear(); }   // reserved: rx() never allocates unless logging
    void clear() { for (int i = 0; i < 32; i++) { lcd[i] = ' '; raw[i] = ' '; } cursor = 0; }

    void rx(uint8_t b) {
        ++bytes_in;
        if (logging) log.push_back(b);
        if (need > 0) { arg[nargs++] = b; if (--need == 0) finish(); return; }
        if (b < 0x80) { put(char(b)); return; }
        cmd = b; nargs = 0;
        switch (b) {
        case 0x85: case 0x86: case 0x87: case 0x88: case 0x89: case 0x8D: case 0x8E: case 0x8F: need = 1; break;
        case 0x93: need = 9; break;
        case 0x8C: clear(); ++lcd_changes; break;
        case 0x80: case 0x81: case 0x83: case 0x90: case 0x91: case 0x92: break;
        default: if (unknown.size() < 64) unknown.push_back(b); break;
        }
    }
    std::string line(int n) const { return std::string(lcd + 16 * n, 16); }
    std::string text() const { return line(0) + "|" + line(1); }

private:
    uint8_t cmd = 0, arg[9] = {};
    int need = 0, nargs = 0;
    void put(char c) {
        char shown = (c >= 0x20 && c < 0x7F) ? c : '~';   // user glyphs 0-15 shown as '~'
        if (lcd[cursor] != shown) ++lcd_changes;
        lcd[cursor] = shown;
        raw[cursor] = uint8_t(c);
        cursor = (cursor + 1) & 31;
    }
    void finish() {
        uint32_t bit = arg[0] < 32 ? 1u << arg[0] : 0;
        switch (cmd) {
        case 0x87: cursor = arg[0] & 31; break;
        case 0x85:   // raw LCD instruction [G]; 2 x 16 DDRAM: line 2 at $40
            if (arg[0] == 0x10) cursor = (cursor + 31) & 31;
            else if (arg[0] == 0x14) cursor = (cursor + 1) & 31;
            else if (arg[0] == 0x01) clear();
            else if (arg[0] == 0x02) cursor = 0;
            else if (arg[0] & 0x80) cursor = ((arg[0] & 0x40) ? 16 : 0) + (arg[0] & 0x0F);
            else if (unknown.size() < 64) { unknown.push_back(0x85); unknown.push_back(arg[0]); }
            break;
        case 0x86: cursor_mode = arg[0]; break;
        case 0x88: slot[arg[0] & 7] = cursor; break;
        case 0x89: cursor = slot[arg[0] & 7]; break;
        case 0x8D: led_on |= bit; led_blink &= ~bit; break;
        case 0x8E: led_on &= ~bit; led_blink &= ~bit; break;
        case 0x8F: led_blink |= bit; break;
        case 0x93: if (arg[0] < 16) for (int i = 0; i < 8; i++) glyph[arg[0]][i] = arg[1 + i]; break;
        }
    }
};

}  // namespace dp2
