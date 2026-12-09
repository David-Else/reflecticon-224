// The hook for the analog stages around the ESPs (the input amplifiers and ADCs, the DACs and output
// filters), shared by the DP/4 and DP/2 machines. A machine with no stage set runs the converters alone
// (adc_plain, dac_plain): bypass, the default until the user decides on a model. A model plugs in by
// deriving from AnalogStage (dp4/core/analog_stage.hpp wraps the DP/4's); the machine calls it on every
// frame at its own sample rate, in its audio thread.
#pragma once
#include <cmath>
#include <cstdint>

namespace ensoniq {

class AnalogStage {
public:
    virtual ~AnalogStage() = default;
    // Control thread, before audio: the machine's rate in Hz and its channel counts. May allocate.
    virtual void reset(double fs, int inputs, int outputs) = 0;
    // Audio thread, one frame: the input jacks (1.0 = converter full scale) to the ADCs' codes, and the
    // DACs' codes to the output jacks. No allocation, no locks.
    virtual void adc(const float* in, int16_t* codes) = 0;
    virtual void dac(const int16_t* codes, float* out) = 0;
    // From input jack to code plus from code to output jack, in machine samples.
    virtual double latency() const = 0;
};

// The converters alone: round(x * 32768), clipped to 16 bits; code / 32768.
inline int16_t adc_plain(float x) {
    const float v = x * 32768.0f;
    return int16_t(v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : std::lrint(v));
}
inline float dac_plain(int16_t c) { return float(c) / 32768.0f; }

}  // namespace ensoniq
