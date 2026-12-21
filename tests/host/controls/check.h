// A tiny test frame: TEST(name) { CHECK(...); }  Arguments: [-v] [prefix].
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

struct TestCase {
    const char* name;
    void (*run)();
};
inline std::vector<TestCase>& testCases()
{
    static std::vector<TestCase> all;
    return all;
}
struct TestRegistration {
    TestRegistration(const char* name, void (*run)()) { testCases().push_back({name, run}); }
};
inline int checkFailures = 0;
#define TEST(name)                                           \
    static void test_##name();                               \
    static TestRegistration registration_##name(#name, test_##name); \
    static void test_##name()
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            printf("    %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond);     \
            if (++checkFailures > 20) exit(1);                                      \
        }                                                                           \
    } while (0)
template <class A, class B>
void checkEqual(const A& a, const B& b, const char* text, const char* file, int line)
{
    if (a == b) return;
    printf("    %s:%d: %s: ", file, line, text);
    if constexpr (requires { std::string(a); }) printf("\"%s\" != \"%s\"\n", std::string(a).c_str(), std::string(b).c_str());
    else printf("%g != %g\n", static_cast<double>(a), static_cast<double>(b));
    if (++checkFailures > 20) exit(1);
}
#define EQUAL(a, b) checkEqual(a, b, #a " == " #b, __FILE__, __LINE__)

inline double milliseconds()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<double>(t.tv_sec) * 1e3 + static_cast<double>(t.tv_nsec) / 1e6;
}
inline int runTests(int argc, char** argv)
{
    bool verbose = false;
    const char* prefix = "";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) verbose = true;
        else prefix = argv[i];
    }
    int ran = 0, failed = 0;
    for (const TestCase& t : testCases()) {
        if (strncmp(t.name, prefix, strlen(prefix)) != 0) continue;
        int before = checkFailures;
        double start = milliseconds();
        if (verbose) printf("  %s\n", t.name);
        fflush(stdout);
        t.run();
        ran++;
        if (checkFailures != before) failed++;
        if (checkFailures != before || verbose)
            printf("  %s: %s (%.0f ms)\n", t.name, checkFailures != before ? "FAILED" : "ok", milliseconds() - start);
    }
    printf("%d tests, %d failed\n", ran, failed);
    return failed || !ran ? 1 : 0;
}
