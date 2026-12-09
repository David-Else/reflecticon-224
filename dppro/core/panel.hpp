// DP Pro front panel as seen from the host's serial channel A (TBA at $F00713).
//
// The OS queues panel bytes in a 512-byte ring ($202FB0, enqueue $18CE, dequeue $1912) and the
// 1 kHz tick sends one byte per tick through $1B9E (waits for TxRDY+TxEMP, then TBA) [V].
// $FF bytes are dropped by the sender, so they act as one-tick pauses in the ring [V].
//
// The command set is the Ensoniq one the DP/4 and DP/2 panels use (Reflecticon dp4/core/panel.h):
//   $00-$7F character at the cursor     $80 reset        $85 nn raw LCD instruction
//   $86 nn cursor display               $87 nn cursor to nn   $88 n / $89 n save / restore cursor
//   $8C clear + home                    $8D/$8E/$8F nn LED on / off / blink
//   $90/$91 highlight start/end         $92 (no text effect)  $93 c b0..b7 define glyph c
// DP Pro difference [V]: the cursor routine ($C92) sends <87, col + 24*(line-1)>, so the display
// is 2 x 24, not 2 x 16. $95 nn is sent at start-up with nn = 24 (line length?) [V sent, G meaning]; $81 and $84 are
// sent once at start-up, meaning unknown (no text effect assumed).
//
// Panel -> host: one byte per key event on channel A, bit 7 = press, bits 4-0 = raw code; the
// serial ISR ($1976) maps raw codes through $1EBE to key ids $3F2-$405 [V]. Names found by
// pressing each code in the emulator and reading the screen / LED it brings up (2026-12-03):
//   [V] by screen: 0 Select Effect (LED 0), 1 Find Effect ("Routing=All FX=All App=All"),
//       2 Algo A (LED 2), 3 Params A (LED 3), 4 Mod A (LED 4), 8 Tweak (LED 6), 10 Algo B (LED 8),
//       11 Params B (LED 9), 12 Mod B (LED 10), 17 Next Page, 20 Save, 21 System/MIDI (LED 14),
//       24 Routing (LED 7), 25 Enter (stops the Enter LED 12 blinking after a selection)
//   [V] by LED: 5 Bypass A (LED 5), 13 Bypass B (LED 11), 18 Compare (LED 13 toggles)
//   [G] 9 Tap (only code with the tap-interval timer, $1A6A), 16 Previous Page, 19 Cancel
//       (reverts an unconfirmed effect selection)
//   unused codes: 6, 7, 14, 15, 22, 23, 26-31 (table entry $FF)
// Value knob: not on the serial link; IRQ3 + PORTA bit 0 (machine.hpp knob_step).
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace dppro {

inline const char *key_name(int raw) {
	static const char *n[32] = {"Select Effect", "Find Effect", "Algo A", "Params A", "Mod A", "Bypass A", "", "",
	                            "Tweak", "Tap", "Algo B", "Params B", "Mod B", "Bypass B", "", "",
	                            "Previous Page", "Next Page", "Compare", "Cancel", "Save", "System/MIDI", "", "",
	                            "Routing", "Enter", "", "", "", "", "", ""};
	return raw >= 0 && raw < 32 ? n[raw] : "";
}
inline int key_raw(const char *name) {
	for (int i = 0; i < 32; i++) if (*key_name(i) && !strcmp(key_name(i), name)) return i;
	return -1;
}

struct Panel {
	static constexpr int W = 24;
	char text[2 * W];
	int cursor = 0, saved[8] = {};
	uint32_t led_on = 0, led_blink = 0; // LEDs 0-31 (higher numbers folded into unknown)
	uint64_t leds_hi_on = 0;
	int need = 0, nargs = 0;
	uint8_t cmd = 0, arg[9] = {};
	uint64_t bytes = 0, clears = 0;
	std::string log; // printable trace of everything received (while logging)
	bool logging = true; // false: no trace (nothing allocates; the plugin runs this way)

	Panel() { clear(); }
	void clear() { for (char &c : text) c = ' '; cursor = 0; }
	std::string line(int l) const { return std::string(text + l * W, W); }

	void put(uint8_t b) {
		bytes++;
		if (need > 0) {
			arg[nargs++] = b;
			if (--need == 0) finish();
			return;
		}
		if (b < 0x80) {
			if (cursor >= 0 && cursor < 2 * W) text[cursor] = (b >= 0x20 && b < 0x7f) ? (char)b : '#';
			cursor = (cursor + 1) % (2 * W);
			if (!logging) return;
			if (b >= 0x20 && b < 0x7f) log += (char)b; else { char t[8]; snprintf(t, 8, "<%02x>", b); add(t); }
			return;
		}
		cmd = b;
		nargs = 0;
		switch (b) {
		case 0x85: case 0x86: case 0x87: case 0x88: case 0x89: case 0x8d: case 0x8e: case 0x8f: case 0x95: need = 1; break;
		case 0x93: need = 9; break;
		default: need = 0; finish(); break;
		}
	}
	void add(const char *s) { if (logging) log += s; }
	void finish() {
		char t[48];
		switch (cmd) {
		case 0x80: clear(); add("\n[reset]"); break;
		case 0x8c: clear(); clears++; add("\n[clr]"); break;
		case 0x87: cursor = arg[0] % (2 * W); snprintf(t, sizeof t, "[@%d]", arg[0]); add(t); break;
		case 0x88: saved[arg[0] & 7] = cursor; break;
		case 0x89: cursor = saved[arg[0] & 7]; break;
		case 0x8d: case 0x8e: case 0x8f: {
			int n = arg[0];
			if (n < 32) {
				uint32_t bit = 1u << n;
				if (cmd == 0x8d) { led_on |= bit; led_blink &= ~bit; }
				if (cmd == 0x8e) { led_on &= ~bit; led_blink &= ~bit; }
				if (cmd == 0x8f) led_blink |= bit;
			}
			snprintf(t, sizeof t, "[LED%d %s]", n, cmd == 0x8d ? "on" : cmd == 0x8e ? "off" : "blink");
			add(t);
			break;
		}
		case 0x85:
			if (arg[0] == 0x01) clear();
			else if (arg[0] == 0x10) cursor = (cursor + 2 * W - 1) % (2 * W);
			else if (arg[0] == 0x14) cursor = (cursor + 1) % (2 * W);
			snprintf(t, sizeof t, "[85 %02x]", arg[0]); add(t);
			break;
		case 0x86: case 0x90: case 0x91: case 0x92: break;
		case 0x93: snprintf(t, sizeof t, "[glyph %02x]", arg[0]); add(t); break;
		case 0x95: snprintf(t, sizeof t, "[95 %02x]", arg[0]); add(t); break;
		default: snprintf(t, sizeof t, "[%02x]", cmd); add(t); break;
		}
	}
};

} // namespace dppro
