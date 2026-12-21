#include <audio/dsp.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace audio {

void toFloat(const int16_t* in, float* out, size_t samples)
{
    for (size_t i = 0; i < samples; i++) out[i] = float(in[i]) * (1.0f / 32768.0f);
}

void toInt16(const float* in, int16_t* out, size_t samples)
{
    for (size_t i = 0; i < samples; i++) {
        float v = in[i] * 32768.0f;
        // Written so that NaN fails the first test.
        if (!(v > -32768.0f)) v = v <= -32768.0f ? -32768.0f : 0.0f;
        if (v > 32767.0f) v = 32767.0f;
        out[i] = static_cast<int16_t>(lrintf(v));
    }
}

namespace {

typedef float Vec __attribute__((vector_size(16), aligned(4)));

inline float dot(const float* a, const float* b, size_t n)      // n % 8 == 0
{
    Vec x = {0, 0, 0, 0}, y = x;
    for (size_t i = 0; i < n; i += 8) {
        x += *reinterpret_cast<const Vec*>(a + i) * *reinterpret_cast<const Vec*>(b + i);
        y += *reinterpret_cast<const Vec*>(a + i + 4) * *reinterpret_cast<const Vec*>(b + i + 4);
    }
    x += y;
    return x[0] + x[1] + x[2] + x[3];
}

double besselI0(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 60; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
        if (term < sum * 1e-15) break;
    }
    return sum;
}

uint64_t gcd(uint64_t a, uint64_t b)
{
    while (b) {
        uint64_t t = a % b;
        a = b, b = t;
    }
    return a;
}

constexpr size_t kTaps = 48;
constexpr size_t kExactPhases = 640;    // above that, interpolate between phases
constexpr size_t kTablePhases = 512;
constexpr double kBeta = 8.5, kCutoff = 0.955;

}  // namespace

void Resampler::configure(int from, int to, int channels)
{
    from = std::max(from, 1), to = std::max(to, 1);
    channels_ = channels == 1 ? 1 : 2;
    if (from == from_ && to == to_ && (from == to || !table_.empty())) return reset();
    from_ = from, to_ = to;
    uint64_t g = gcd(uint64_t(from), uint64_t(to));
    in_ = uint64_t(from) / g, out_ = uint64_t(to) / g;
    table_.clear();
    if (from != to) {
        // Going down, the pass band shrinks with the output rate and the filter
        // gets longer by the same factor.
        double scale = std::min(1.0, double(to) / from);
        taps_ = (size_t(std::ceil(kTaps / scale)) + 7) & ~size_t(7);
        half_ = taps_ / 2;
        interpolate_ = out_ > kExactPhases;
        phases_ = interpolate_ ? kTablePhases : size_t(out_);
        table_.resize((phases_ + 1) * taps_);
        double cutoff = kCutoff * scale, norm = 1 / besselI0(kBeta);
        for (size_t p = 0; p <= phases_; p++) {
            float* row = &table_[p * taps_];
            double sum = 0;
            for (size_t k = 0; k < taps_; k++) {
                double d = double(k) - double(half_ - 1) - double(p) / double(phases_);
                double x = M_PI * cutoff * d, w = d / double(half_);
                double v = std::fabs(x) < 1e-9 ? 1 : std::sin(x) / x;
                v *= w * w >= 1 ? 0 : besselI0(kBeta * std::sqrt(1 - w * w)) * norm;
                row[k] = float(v);
                sum += v;
            }
            // The same gain for every phase, or a steady signal would ripple.
            for (size_t k = 0; k < taps_; k++) row[k] = float(row[k] / sum);
        }
    }
    reset();
}

void Resampler::reset()
{
    phase_ = 0;
    start_ = 0;
    for (auto& d : data_) d.assign(passThrough() ? 0 : half_ - 1, 0.0f);
}

size_t Resampler::needed(size_t frames) const
{
    if (!frames) return 0;
    size_t need = passThrough()
        ? start_ + frames
        : start_ + size_t((phase_ + uint64_t(frames - 1) * in_) / out_) + taps_;
    return need > data_[0].size() ? need - data_[0].size() : 0;
}

size_t Resampler::pending() const
{
    size_t passed = start_ + (passThrough() ? 0 : half_ - 1), size = data_[0].size();
    return size > passed ? size - passed : 0;
}

void Resampler::push(const float* in, size_t frames)
{
    for (int c = 0; c < channels_; c++) {
        size_t old = data_[c].size();
        data_[c].resize(old + frames);
        float* to = data_[c].data() + old;
        for (size_t i = 0; i < frames; i++) to[i] = in[i * size_t(channels_) + size_t(c)];
    }
}

void Resampler::pushSilence(size_t frames)
{
    for (int c = 0; c < channels_; c++) data_[c].resize(data_[c].size() + frames, 0.0f);
}

size_t Resampler::pull(float* out, size_t frames)
{
    size_t size = data_[0].size(), step = size_t(channels_), done = 0;
    if (passThrough()) {
        done = std::min(frames, size - start_);
        for (int c = 0; c < channels_; c++)
            for (size_t i = 0; i < done; i++) out[i * step + size_t(c)] = data_[c][start_ + i];
        start_ += done;
    } else {
        for (; done < frames && start_ + taps_ <= size; done++) {
            for (int c = 0; c < channels_; c++) {
                const float* x = data_[c].data() + start_;
                if (interpolate_) {
                    double at = double(phase_) * double(phases_) / double(out_);
                    size_t p = std::min(size_t(at), phases_ - 1);
                    float a = dot(x, &table_[p * taps_], taps_);
                    float b = dot(x, &table_[(p + 1) * taps_], taps_);
                    out[c] = a + (b - a) * float(at - double(p));
                } else {
                    out[c] = dot(x, &table_[size_t(phase_) * taps_], taps_);
                }
            }
            out += step;
            phase_ += in_;
            start_ += size_t(phase_ / out_);
            phase_ %= out_;
        }
    }
    size_t drop = std::min(start_, size);
    if (drop >= 1024 || drop == size) {
        for (int c = 0; c < channels_; c++)
            data_[c].erase(data_[c].begin(), data_[c].begin() + long(drop));
        start_ -= drop;
    }
    return done;
}

}  // namespace audio
