// A few lines of test framework, the test signal and measurements.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

inline int failures = 0;
#define CHECK(condition, ...)                                                  \
    do {                                                                       \
        if (!(condition)) {                                                    \
            failures++;                                                        \
            printf("%s:%d: failed: %s  ", __FILE__, __LINE__, #condition);     \
            printf("" __VA_ARGS__);                                            \
            printf("\n");                                                      \
        }                                                                      \
    } while (0)

struct Test { const char* name; void (*run)(); };
inline std::vector<Test>& tests() { static std::vector<Test> list; return list; }
#define TEST(name)                                                             \
    static void name();                                                        \
    static bool name##_added = (tests().push_back({#name, name}), true);       \
    static void name()

// Arguments: [-v] [prefix]
inline int runTests(int argc, char** argv)
{
    std::string prefix = argc > 1 && argv[argc - 1][0] != '-' ? argv[argc - 1] : "";
    int count = 0;
    setvbuf(stdout, nullptr, _IOLBF, 0);
    for (auto& t : tests()) {
        if (std::string(t.name).compare(0, prefix.size(), prefix)) continue;
        int before = failures;
        t.run();
        printf("%s %s\n", failures == before ? "ok  " : "FAIL", t.name);
        count++;
    }
    printf("%d tests, %d failures\n", count, failures);
    return failures ? 1 : 0;
}

// The same tones as data/make.py.
inline double signalAt(int channel, double t)
{
    if (channel % 2 == 0) return 0.4 * sin(2 * M_PI * 440 * t) + 0.2 * sin(2 * M_PI * 3000 * t);
    return 0.5 * sin(2 * M_PI * (300 + 400 * t) * t);
}

// Signal to noise ratio in dB of interleaved `got` against `want`.
inline double snr(const float* got, const float* want, size_t n)
{
    double signal = 0, noise = 0;
    for (size_t i = 0; i < n; i++) {
        double d = double(got[i]) - double(want[i]);
        signal += double(want[i]) * double(want[i]), noise += d * d;
    }
    return noise > 0 ? 10 * log10(signal / noise) : 200;
}
