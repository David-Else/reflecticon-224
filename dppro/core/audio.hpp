// Audio side of the DP Pro model: the two ESP2 cores, the serial lines between them and the
// converters, run once per sample frame.
//
// Wiring [V from the shells' SER_CONF and SER use, ROM objects shellA/shellB]:
//   ESP-A SER_CONF $7300: inputs SER0, 1, 4, 5, 6; outputs SER2, 3, 7
//   ESP-B SER_CONF $0F00: inputs SER0-3;            outputs SER4-7 (B never writes SER7)
//   line 0 -> both chips: analog input (ADC) [G: the mixers call SER0 "ANA Inp"]
//   line 1 -> both chips: digital input [G: "DIG Inp"]
//   line 2 A->B: B's "A>B Inp" mixer input        line 3 A->B: A's input mix
//   line 4 B->A: B's output, mixed by A into SER7 lines 5, 6 B->A
//   line 7: A's final output -> DAC (and digital out) [G]
// So each line n is driven by the chip whose SER_CONF marks n as an output and read by the chip
// that marks it as an input; lines 0/1 come from the converters. The drive direction is read
// from each chip's SER_CONF every frame, so a program that reconfigures the lines is followed.
//
// Timing [V spec 8: SER SPRs are double buffered]: data written in frame k is shifted out during
// frame k+1 and readable by the receiver in frame k+2. The ESP2 core keeps SER SPRs as plain
// registers (like esp2sim.py), so the two-frame line delay is modelled here. The DAC gets the
// sample being shifted out (written in the previous frame); the ADC sample of frame k is
// readable in frame k+1.
#pragma once
#include "esp2/esp2.hpp"
#include "esp_port.hpp"
#include <cstdint>

namespace dppro {

struct EspCore : EspPort {
	esp2::Chip chip;
	unsigned frames = 0, overruns = 0, stalls = 0;
	EspCore() : chip(0x700000, 0x200000, esp2::Trunc::FromHardConf) {}
	uint8_t host_read(unsigned a) override { return chip.host_read(a); }
	void host_write(unsigned a, uint8_t v) override { chip.host_write(a, v); }
};

struct AudioBus {
	EspCore esp[2];
	int32_t stage1[8][2] = {}; // written last frame, shifting out now
	int32_t stage2[8][2] = {}; // readable by receivers this frame
	int32_t adc_now[2] = {}, adc_in[2] = {}, dig_in[2] = {};
	int32_t dac[2] = {};
	uint64_t frame = 0;
	int last_lines[2] = {0, 0};

	static unsigned inputs(const esp2::Chip &c) { return (c.peek_reg(0x3f2) >> 8) & 0xff; }

	void run_frame() {
		// receivers read the lines driven two frames ago; converters feed lines 0 and 1
		for (int c = 0; c < 2; c++) {
			esp2::Chip &ch = esp[c].chip;
			unsigned in = inputs(ch);
			for (unsigned n = 0; n < 8; n++) {
				if (!(in & (1u << n))) continue;
				if (n == 0) ch.ser_write(0, adc_in[0], adc_in[1]);
				else if (n == 1) ch.ser_write(1, dig_in[0], dig_in[1]);
				else ch.ser_write(n, stage2[n][0], stage2[n][1]);
			}
		}
		for (int c = 0; c < 2; c++) {
			int r = esp[c].chip.run_frame();
			last_lines[c] = r;
			if (r > 0) esp[c].frames++;
			else if (r < 0) esp[c].overruns++;
			else esp[c].stalls++;
		}
		// shift the lines: what each driver wrote this frame starts shifting out next frame
		for (unsigned n = 2; n < 8; n++) {
			stage2[n][0] = stage1[n][0];
			stage2[n][1] = stage1[n][1];
			int drv = -1;
			for (int c = 0; c < 2; c++)
				if (!(inputs(esp[c].chip) & (1u << n))) { drv = c; break; } // ESP-A first on line 7
			if (drv >= 0) {
				stage1[n][0] = esp[drv].chip.ser_left(n);
				stage1[n][1] = esp[drv].chip.ser_right(n);
			}
		}
		dac[0] = stage1[7][0];
		dac[1] = stage1[7][1];
		adc_in[0] = adc_now[0];
		adc_in[1] = adc_now[1];
		frame++;
	}
};

} // namespace dppro
