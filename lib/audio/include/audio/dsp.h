// Signal processing shared by the sound service, the library and tests.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace audio {

void toFloat(const int16_t* in, float* out, size_t samples);
void toInt16(const float* in, int16_t* out, size_t samples);    // rounded, limited; NaN = 0

// Sample rate conversion for one or two channels with a windowed-sinc filter
// (Kaiser, 48 taps, more when the rate goes down).  Output frame n is the input
// at time n * from / to exactly: no delay is added, instead the filter looks
// lookahead() input frames ahead.  Equal rates copy the samples unchanged.
class Resampler {
public:
    void configure(int from, int to, int channels);
    void reset();
    bool passThrough() const { return from_ == to_; }
    size_t lookahead() const { return passThrough() ? 0 : half_; }
    // Input frames missing before `frames` output frames can be produced.
    size_t needed(size_t frames) const;
    // Input frames pushed whose time has not come yet.
    size_t pending() const;
    void push(const float* interleaved, size_t frames);
    void pushSilence(size_t frames);            // at the end: lookahead() frames
    size_t pull(float* interleaved, size_t frames);     // may return fewer
private:
    int from_ = 1, to_ = 1, channels_ = 1;
    size_t taps_ = 0, half_ = 0, phases_ = 0;
    bool interpolate_ = false;
    uint64_t in_ = 1, out_ = 1, phase_ = 0;     // step in/out, position phase/out
    std::vector<float> table_;                  // (phases + 1) * taps
    std::vector<float> data_[2];                // input not consumed yet
    size_t start_ = 0;                          // of the current filter window
};

}  // namespace audio
