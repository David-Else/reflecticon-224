// analog.h - DP/4(+) analog path: input jacks -> ADC codes and DAC codes -> output jacks, for four channels.
//
// Plain C++17, no framework, no allocation after setup(). Self-contained: the only other file it needs is the
// generated analog_data.h (../tools/gen_analog.py, from the DP/4+ analog board schematic 401025101 Rev D).
// It knows nothing of the machine: feed it what the machine's converters see.
//
//   host -> [rate bridge: host -> fs] -> adc() -> codes -> Machine::run4() -> codes -> dac() -> [bridge] -> host
//
// Chains (ideal op-amps, values from the schematic; see ../notes for the transcription and what is open):
//   adc():  diff amp (+4/-10 switched), input level pot, pre-emphasis (+10 dB shelf, 2.74/8.64 kHz), the M1
//           '18 KHZ' module as its 0.5 passband gain only (no part number, no internals), U24A, the ADC
//           track-and-hold's 1.6 us lag; then 16-bit quantisation (round to nearest, clip).
//   dac():  zero-order hold of one machine period with the S&H acquisition edge, reconstruction filter (MFB,
//           19.3 kHz Q 2.73 + 32.7 kHz), de-emphasis, output driver (+4/-10 switched), 300 ohm / 470 pF.
// Each chain is one FIR from the exact continuous response (no per-stage discretisation) plus one-pole
// high-passes for the coupling capacitors (0.08, 0.78, 1.88 Hz in; 0.78 Hz out).
// Levels: 1.0 = converter full scale; both chains have gain +1 in the midband (the front-panel level pots,
// flat to > 600 kHz, set the absolute level). Pre-emphasis lifts treble ~8.4 dB before the ADC, so treble
// near full scale clips there, as on the hardware.
//
// Rates: adc() runs at the machine rate fs = 4,608,000/129 Hz. dac() runs at oversample x fs (1 or 4): at 1
// the output is band-limited to fs/2 (rolled off from 16.5 kHz); at 4 it keeps the images the hardware puts
// out above fs/2 (the ZOH null at 2 fs ends the band), for a host-rate resampler to take from there.
// Disabled (setup(..., false)): converters only. adc() = round(x * 32768) clipped, dac() at oversample 1 =
// code / 32768 exactly, so int16 -> float -> adc() and dac() -> float -> int16 are bit-identical to no model.
// (Disabled at oversample 4 repeats each sample: use oversample 1 when off.)
#pragma once
#include <cstdint>

namespace dp4 {

class Analog {
public:
	enum class Level { Minus10, Plus4 };   // DP/4+ rear switch SW1 (sheet 13); the classic has neither (see notes)
	static constexpr int kCh = 4;
	static constexpr int kMaxTaps = 192;
	static double fs() { return 4608000.0 / 129.0; }

	void setup(Level level = Level::Minus10, int oversample = 1, bool enabled = true);
	void reset();                          // silence; keeps the settings

	// ADC side, machine rate. in[c][k] for k < n (c = input 1-4); writes n frames of interleaved codes
	// (in1 in2 in3 in4 ...), the layout Machine::run4() takes. in4 variant: interleaved floats.
	void adc(const float *const in[kCh], int n, int16_t *codes);
	void adc_interleaved(const float *in4, int n, int16_t *codes);

	// DAC side. n frames of interleaved codes -> out[c][k] for k < n * oversample(). out4 variant: interleaved.
	void dac(const int16_t *codes, int n, float *const out[kCh]);
	void dac_interleaved(const int16_t *codes, int n, float *out4);

	// Delay from jack to code (latency_in) and from code to jack (latency_out), in machine samples: group delay
	// at 1 kHz of the modelled chain plus the FIR's pre-delay (0 when disabled). The analog chains themselves:
	// latency_in() - 32 = -0.9 (pre-emphasis leads), latency_out() - pre = 2.0 (ZOH half sample, filters).
	double latency_in() const { return lat_in_; }
	double latency_out() const { return lat_out_; }

	int oversample() const { return os_; }
	bool enabled() const { return on_; }
	Level level() const { return level_; }
	long clips() const { return clips_; }  // ADC codes clipped since reset()

private:
	struct Hp { double b0 = 1, c = 0, x1 = 0, y1 = 0; double run(double x) { double y = b0 * (x - x1) + c * y1; x1 = x; y1 = y; return y; } };
	struct Fir {                            // history doubled so the dot product is contiguous
		float h[kMaxTaps * 2] = {};
		int pos = 0;
		void reset() { for (float &v : h) v = 0; pos = 0; }
	};
	static float dot(const float *a, const float *b, int n) { float s = 0; for (int i = 0; i < n; i++) s += a[i] * b[i]; return s; }
	static int16_t quant(double v, long &clips);

	Level level_ = Level::Minus10;
	int os_ = 1;
	bool on_ = true;
	double lat_in_ = 0, lat_out_ = 0;
	long clips_ = 0;
	// reversed taps: in (machine rate), out (oversample phases, each `out_len_` long)
	float in_taps_[kMaxTaps] = {};
	float out_taps_[kMaxTaps] = {};
	int in_len_ = 0, out_len_ = 0;
	int n_in_hp_ = 0, n_out_hp_ = 0;
	Hp in_hp_[kCh][4], out_hp_[kCh][2];
	Fir in_fir_[kCh], out_fir_[kCh];
};

}  // namespace dp4
