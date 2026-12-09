// panel.h - DP/4 keypad/display board, as seen from the main board's 6850 ACIA ($1800).
//
// An interface model only: the classic DP/4's panel controller ROM is not dumped and no classic schematic
// exists. It decodes the bytes the OS sends and produces the bytes the OS reads. Tags:
//   [V] read from the DP/4 1.15 host code (address given)   [G] guessed from how the host code uses it
// Round 4 (2026-12-01): $85, $86, $88/$89, $92, key names and LED numbers settled from the host code; the
// command decoding is agreed with the DP/2 session (ensoniq/dp2/emu/panel.h keeps its own copy: the DP/2 1.02 OS
// sends the same codes from the same kinds of call sites). The DP/4+ keypad/display sheet 4 (401024101 Rev D)
// shows a 2 x 16 HD44780-type LCD and 32 LEDs in an 8 x 4 matrix (two 7-segment digits, unit select, bypass,
// source and mode LEDs). The DP/4+ drives them through a panel controller too: U31, an MC68HC05C4 on its digital
// board (401024201 Rev C, sheet 9), on the serial DISPOUT/DISPIN lines, driving the COL/AN matrix, the LCD and
// the key ROWs. Its ROM is not dumped either, so how its matrix cells map to this protocol's LED numbers is
// not known; the LED inventory agrees. (Corrected in round 11: this said the DP/4+ had no panel controller.)
//
// Host -> panel (one byte per OCF tick from the ring $5050-$506F, $840D; or direct, $B385):
//   $00-$7F  character at the cursor, cursor advances                          [G] (ASCII strings)
//            $0D, $0E: the glyphs defined at boot ($B35C): $0D = the feedback arrow (right arrow over left
//            arrow; used in "[A<0D>B] feedback" and preset names), $0E = a block 5 wide, rows 1-4 [V] bitmaps
//   $80      panel reset: sent first at power-on ($B348), then the OS waits 30 ticks ($C19D); also sent by
//            System+Cancel ($A461) before the OS spins with interrupts off       [V] use, [G] meaning
//   $81,$83  sent once after the glyph downloads ($B36A)                        [V] sent, meaning ?
//   $85 nn   raw LCD instruction [G strong]: the name editor ($9AA9) moves to the character, reprints it and
//            sends <85 10>; $10 is the HD44780 "cursor left" instruction, which leaves the cursor on it.
//            Modelled: $10 left, $14 right, $01 clear, $02 home, $80+a set address (line 2 at $40)
//   $86 nn   cursor display: <86 02> when name editing starts ($9A34), <86 00> when it ends ($9A5E) and on any
//            mode change out of mode 4 ($9FCE) [V use]; bit 1 cursor on, bit 0 blink (HD44780) [G]
//   $87 nn   cursor to position nn, 0-15 line 1, 16-31 line 2                  [G] (string layout)
//   $88 n    save the cursor position in slot n (0-7); no effect on the text   [V use, G name]
//   $89 n    move the cursor to saved slot n                                   [V use, G name]
//            The page drawer ($A7B6) sends, per field k: label, <88 k> <88 07> <89 07>, value ($A83B); after
//            the last field <89 cur> <88 07> ($A82B). A value change ($AF76, $A872) sends <89 07> and reprints
//            the value: slot 7 is the field being edited and slots 0-6 the fields' value positions [V].
//            Checked by running the OS: after a knob turn the reprinted value lands on its field (check.py).
//   $8C      clear display and home; the OS waits 2 ticks after it ($B44A)     [G]
//   $8D nn   LED nn on; $8E nn off; $8F nn blink ($B486/$B48E/$B48A)           [V] codes, [G] effect
//            LED numbers [V]: 0 Config, 1-4 unit select D C B A ($CE00), 5 System, 6 Edit, 13 Select
//            ($9195, $95F4, $9861: the mode keys), 9-12 bypass D C B A ($CDFC; unit byte 0 bit 7);
//            16-23 left digit, 24-31 right digit, segment a = 23/31 ... g = 17/25, dp = 16/24 [G from the
//            values: '5' = $B6, '0' = $FC]. 7, 8, 14, 15 are never sent. Edit blinks while the unit's preset
//            is edited ($973E); Select blinks after a new config is chosen until it is confirmed ($AE5E).
//            Select-mode unit LEDs per Source Config ($CDEC): 4U lights A-D for any unit, 2 Source A+B / C+D.
//   $90/$91  around the selected field's value: start/end of highlight           [V use, G look]
//   $92      sent at the start of the config-select screen ($959E) and before a page's Write action runs
//            ($AB0E, after <91>); no effect on the text. Probably edit cursor off [V use, G meaning]
//   $93 c b0..b7  define 5x8 glyph c; row 0 first, bit 4 = left column ($B373; HD44780 CGRAM) [V] format
//   The display-string path ($B407) turns $80-$82, $84, $94 and codes above $98 into $00 [V], so only $83,
//   $85-$93 and $95-$98 can come from strings. $8A, $8B, $95-$98 are never seen.
//
// Panel -> host (IRQ1 handler $8699):
//   one byte per key event: bits 0-3 = raw key code 0-15; table $D2B3 maps it to key 0-13; raw 9 and 14
//   are invalid and trap with SWI 5. Bit 7 = 1 runs handler $A313, 0 runs $A4B5            [V]
//   bit 7 = 1 is a press and 0 a release [G]: keys 8/9 auto-repeat while held ($A347, $5093); System held
//   ($5094) with A-D, Config or Cancel selects hidden functions ($A42D) [V].
//   Raw code -> key -> name (key handlers [V]; names from the manual's panel and the LED numbers):
//     raw 0 Config (key 4, LED 0)   raw 1-4 D C B A (keys 3-0, LEDs 1-4)   raw 5 System (key 7, LED 5)
//     raw 6 Edit (key 6, LED 6)     raw 13 Select (key 5, LED 13)          raw 12 '<' (key 8), raw 11 '>' (key 9)
//     raw 10 Write/Copy (key 11)    raw 8 Cancel/Undo (key 10)             raw 7 footswitch 1 (key 12),
//     raw 15 footswitch 2 (key 13)
//   Keys 5-7 set the mode ($9F8B: $508F = 0 Select, 1 Edit, 2 System) [V]. Keys 12/13 report press and release
//   ($A425/$A4C1, state $4ED7/$4ED8) and act per the System page's footswitch setting ($4C6C/$4C6D; 1 = next
//   preset, $A533) [V]: on the classic DP/4 the footswitch jack is read through the panel controller [G].
//   Raw codes equal LED numbers for every key that has an LED (0-6, 13) [V tables]: the panel scans one matrix.
// Data knob: not on the ACIA. Input capture (P20 edge, ICF $ADE5) with direction on P21 (1 = +1)  [V]
// Signal/Peak LEDs: no host command drives them (none of the LED numbers above) [V]. The gate array's level
//   outputs light them, three per input (core/SOURCE.md, "The Signal/Peak LEDs"). The MIDI LED is the right
//   digit's point, LED 24, which the OS drives (core/SOURCE.md, "The panel LEDs").
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dp4 {

// raw key code -> name ("" = invalid code, traps in the OS)
inline const char *key_name(int raw) {
	static const char *n[16] = {"Config", "D", "C", "B", "A", "System", "Edit", "Foot1",
	                            "Cancel", "", "Write", ">", "<", "Select", "", "Foot2"};
	return raw >= 0 && raw < 16 ? n[raw] : "";
}
// key name -> raw code (-1 if unknown)
inline int key_raw(const std::string &name) {
	for (int r = 0; r < 16; r++) if (*key_name(r) && name == key_name(r)) return r;
	return -1;
}
// LED number -> name ("" = never sent)
inline const char *led_name(int n) {
	static const char *s[16] = {"Config", "Dsel", "Csel", "Bsel", "Asel", "System", "Edit", "",
	                            "", "Dbyp", "Cbyp", "Bbyp", "Abyp", "Select", "", ""};
	return n >= 0 && n < 16 ? s[n] : n < 24 ? "digitL" : n < 32 ? "digitR" : "";
}

struct Panel {
	char lcd[32];
	uint8_t raw[32];                  // the codes behind lcd
	uint8_t glyph[16][8] = {};
	uint32_t led_on = 0, led_blink = 0;
	int cursor = 0;
	int slot[8] = {};                 // $88 / $89 saved cursor positions
	uint8_t cursor_mode = 0;          // $86 argument (bit 1 cursor on, bit 0 blink) [G]
	bool highlight = false;           // between $90 and $91
	uint32_t n92 = 0;                 // $92 count (meaning unknown)
	struct Bytes64 {                  // fixed storage (no allocation on the audio thread); extra bytes dropped
		uint8_t b[64] = {}; unsigned n = 0;
		void push_back(uint8_t v) { if (n < 64) b[n++] = v; }
		unsigned size() const { return n; }
		bool empty() const { return n == 0; }
		const uint8_t *begin() const { return b; }
		const uint8_t *end() const { return b + n; }
		uint8_t operator[](unsigned i) const { return b[i]; }
	} unknown;                        // unknown command bytes seen, in order (first 64)
	uint64_t bytes_in = 0;
	std::vector<uint8_t> log;         // every byte received, when log_bytes is set
	bool log_bytes = false;
	uint32_t lcd_changes = 0;
	uint32_t cmd_count[32] = {};      // commands $80-$9F received

	Panel() { clear(); }
	void clear() { for (int i = 0; i < 32; i++) { lcd[i] = ' '; raw[i] = ' '; } cursor = 0; }

	// a byte from the host
	void rx(uint8_t b) {
		++bytes_in;
		if (log_bytes && log.size() < (1u << 20)) log.push_back(b);
		if (need > 0) { arg[nargs++] = b; if (--need == 0) finish(); return; }
		if (b < 0x80) { put(b); return; }
		if (b < 0xa0) ++cmd_count[b - 0x80];
		cmd = b; nargs = 0;
		switch (b) {
		case 0x85: case 0x86: case 0x87: case 0x88: case 0x89: case 0x8d: case 0x8e: case 0x8f: need = 1; break;
		case 0x93: need = 9; break;
		case 0x8c: clear(); ++lcd_changes; break;
		case 0x90: highlight = true; break;
		case 0x91: highlight = false; break;
		case 0x92: ++n92; break;
		case 0x80: case 0x81: case 0x83: break;   // reset / init codes
		default: if (unknown.size() < 64) unknown.push_back(b); break;
		}
	}

	std::string line(int n) const { return std::string(lcd + 16 * n, 16); }
	std::string text() const { return line(0) + "|" + line(1); }
	// LED names that are on (blinking ones marked '*'), digits as "digits=XY"
	std::string leds() const {
		std::string s;
		for (int n = 0; n < 16; n++) if (led_on >> n & 1) { s += led_name(n); if (led_blink >> n & 1) s += '*'; s += ' '; }
		s += "digits=" + std::string(1, seg_char(uint8_t(led_on >> 16))) + seg_char(uint8_t(led_on >> 24));
		return s;
	}
	// 7-segment byte (a = bit 7 ... g = bit 1, dp = bit 0) -> character
	static char seg_char(uint8_t v) {
		static const uint8_t code[] = {0xfc, 0x60, 0xda, 0xf2, 0x66, 0xb6, 0xbe, 0xe0, 0xfe, 0xf6, 0xe6};
		static const char chr[] = "0123456789";
		v &= 0xfe;
		for (int i = 0; i < 11; i++) if (code[i] == v) return chr[i < 10 ? i : 9];   // two forms of '9'
		if (v == 0x02) return '-';
		if (v == 0) return ' ';
		return '?';
	}

private:
	uint8_t cmd = 0, arg[9] = {};
	int need = 0, nargs = 0;
	void put(uint8_t c) {
		char shown = (c >= 0x20 && c < 0x7f) ? char(c) : (c == 0x0d ? '{' : c == 0x0e ? '}' : '?');
		if (lcd[cursor] != shown) ++lcd_changes;
		lcd[cursor] = shown; raw[cursor] = c;
		cursor = (cursor + 1) & 31;
	}
	void finish() {
		uint32_t bit = arg[0] < 32 ? 1u << arg[0] : 0;
		switch (cmd) {
		case 0x85:   // raw LCD instruction [G]; 2 x 16 DDRAM with line 2 at $40
			if (arg[0] == 0x10) cursor = (cursor + 31) & 31;
			else if (arg[0] == 0x14) cursor = (cursor + 1) & 31;
			else if (arg[0] == 0x01) clear();
			else if (arg[0] == 0x02) cursor = 0;
			else if (arg[0] & 0x80) cursor = ((arg[0] & 0x40) ? 16 : 0) + (arg[0] & 0x0f);
			else if (unknown.size() < 62) { unknown.push_back(0x85); unknown.push_back(arg[0]); }
			break;
		case 0x86: cursor_mode = arg[0]; break;
		case 0x87: cursor = arg[0] & 31; break;
		case 0x88: slot[arg[0] & 7] = cursor; break;
		case 0x89: cursor = slot[arg[0] & 7]; break;
		case 0x8d: led_on |= bit; led_blink &= ~bit; break;
		case 0x8e: led_on &= ~bit; led_blink &= ~bit; break;
		case 0x8f: led_blink |= bit; break;
		case 0x93: if (arg[0] < 16) for (int i = 0; i < 8; i++) glyph[arg[0]][i] = arg[1 + i]; break;
		}
	}
};

} // namespace dp4
