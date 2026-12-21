// Sample format and rate conversion, with numbers for docs/AUDIO.md.
#include <audio/dsp.h>

#include "check.h"

using audio::Resampler;

// Everything `in` gives, taken in uneven pieces.
static std::vector<float> convert(int from, int to, int channels, const std::vector<float>& in)
{
    Resampler r;
    r.configure(from, to, channels);
    std::vector<float> out;
    size_t step = size_t(channels), at = 0, total = in.size() / step;
    size_t want = size_t(uint64_t(total) * uint64_t(to) / uint64_t(from));
    unsigned seed = 1;
    bool ended = false;
    while (out.size() / step < want) {
        size_t n = 1 + (seed = seed * 1103515245 + 12345) / 65536 % 700;
        n = std::min(n, want - out.size() / step);
        size_t need = std::min(r.needed(n), total - at);
        r.push(&in[at * step], need);
        at += need;
        if (at == total && !ended) r.pushSilence(r.lookahead()), ended = true;
        size_t old = out.size();
        out.resize(old + n * step);
        size_t got = r.pull(&out[old], n);
        CHECK(got == n || at == total, "%zu of %zu", got, n);
        out.resize(old + got * step);
        if (!got) break;
    }
    return out;
}

static double toneQuality(int from, int to, double hz)
{
    std::vector<float> in(size_t(from) / 2);
    for (size_t i = 0; i < in.size(); i++) in[i] = float(0.9 * sin(2 * M_PI * hz * double(i) / from));
    auto out = convert(from, to, 1, in);
    CHECK(out.size() == uint64_t(from / 2) * uint64_t(to) / uint64_t(from), "%d -> %d: %zu frames", from, to, out.size());
    // The ends contain the step from and to silence.
    size_t skip = size_t(to) / 20, n = out.size() - 2 * skip;
    std::vector<float> want(out.size());
    for (size_t i = 0; i < out.size(); i++) want[i] = float(0.9 * sin(2 * M_PI * hz * double(i) / to));
    return snr(&out[skip], &want[skip], n);
}

TEST(dsp_resampler_quality)
{
    struct { int from, to; double top; } pairs[] = {
        {44100, 48000, 18000}, {48000, 44100, 18000}, {22050, 48000, 9000}, {11025, 48000, 4500},
        {8000, 48000, 3300},   {32000, 48000, 13000}, {96000, 48000, 20000}, {88200, 48000, 20000},
        {192000, 48000, 20000}, {44100, 44099, 18000}, {47999, 48000, 19000}};
    printf("     SNR in dB of a full-scale tone at\n     %-16s %7s %7s %7s\n", "", "440 Hz", "3 kHz", "highest");
    for (auto& p : pairs) {
        double a = toneQuality(p.from, p.to, 440), b = toneQuality(p.from, p.to, 3000);
        double c = toneQuality(p.from, p.to, p.top);
        printf("     %6d -> %6d %7.1f %7.1f %7.1f (%.0f Hz)\n", p.from, p.to, a, b, c, p.top);
        CHECK(a > 85 && b > 85 && c > 60);
    }
}

TEST(dsp_resampler_rejects_what_does_not_fit)
{
    // 30 kHz cannot exist at 48 kHz: the filter must remove it instead of
    // folding it down to 18 kHz.
    std::vector<float> in(48000);
    for (size_t i = 0; i < in.size(); i++) in[i] = float(0.9 * sin(2 * M_PI * 30000 * double(i) / 96000));
    auto out = convert(96000, 48000, 1, in);
    double sum = 0;
    for (size_t i = 1000; i < out.size() - 1000; i++) sum += double(out[i]) * double(out[i]);
    double level = 10 * log10(sum / double(out.size() - 2000) / (0.9 * 0.9 / 2));
    printf("     30 kHz at 96 -> 48 kHz: %.1f dB\n", level);
    CHECK(level < -80);
}

TEST(dsp_resampler_exact_cases)
{
    std::vector<float> in(2000);
    for (size_t i = 0; i < in.size(); i++) in[i] = float(sin(double(i * i)));
    CHECK(convert(48000, 48000, 2, in) == in);
    // A constant stays constant with every phase, and channels stay apart.
    for (size_t i = 0; i < in.size(); i++) in[i] = i & 1 ? 0.5f : -0.25f;
    auto out = convert(44100, 48000, 2, in);
    for (size_t i = 100; i < out.size() - 100; i++)
        if (fabsf(out[i] - (i & 1 ? 0.5f : -0.25f)) > 1e-5f) {
            CHECK(false, "at %zu: %f", i, double(out[i]));
            break;
        }
    // Extreme ratios work, too.
    CHECK(convert(2000, 48000, 1, in).size() == 48000);
    CHECK(convert(384000, 8000, 1, in).size() == 41);
}

TEST(dsp_formats)
{
    std::vector<int16_t> all(65536), back(65536);
    for (int i = 0; i < 65536; i++) all[size_t(i)] = int16_t(i - 32768);
    std::vector<float> f(65536);
    audio::toFloat(all.data(), f.data(), 65536);
    audio::toInt16(f.data(), back.data(), 65536);
    CHECK(all == back);
    float odd[] = {1.0f, -1.0f, 5e9f, -5e9f, NAN, INFINITY, -INFINITY};
    int16_t got[7], want[] = {32767, -32768, 32767, -32768, 0, 32767, -32768};
    audio::toInt16(odd, got, 7);
    CHECK(!memcmp(got, want, sizeof(got)));
}

int main(int argc, char** argv) { return runTests(argc, argv); }
