// Minimal test registry for the lib/web suite.
#pragma once

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

struct TestCase {
    const char* name;
    void (*run)();
};
std::vector<TestCase>& testRegistry();
extern int g_failures;
extern bool g_verbose;
std::string readFile(const std::string& path, bool* ok = nullptr);
bool writeFile(const std::string& path, std::string_view data);
// Directory for pictures and reports: tests/out/web (created on demand).
std::string outputDir();

struct TestRegistrar {
    TestRegistrar(const char* name, void (*run)()) { testRegistry().push_back({name, run}); }
};
#define TEST(name) \
    static void test_##name(); \
    static TestRegistrar registrar_##name(#name, test_##name); \
    static void test_##name()

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            printf("    FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

#define CHECK_EQ(a, b) \
    do { \
        auto va = (a); \
        auto vb = (b); \
        if (!(va == vb)) { \
            printf("    FAIL %s:%d: %s == %s\n      left:  %s\n      right: %s\n", __FILE__, \
                   __LINE__, #a, #b, testToString(va).c_str(), testToString(vb).c_str()); \
            g_failures++; \
        } \
    } while (0)

#define CHECK_NEAR(a, b, eps) \
    do { \
        double va = (a), vb = (b); \
        if (!(va - vb <= (eps) && vb - va <= (eps))) { \
            printf("    FAIL %s:%d: %s ~ %s (%g vs %g)\n", __FILE__, __LINE__, #a, #b, va, vb); \
            g_failures++; \
        } \
    } while (0)

inline std::string testToString(const std::string& v) { return "\"" + v + "\""; }
inline std::string testToString(std::string_view v) { return "\"" + std::string(v) + "\""; }
inline std::string testToString(const char* v) { return std::string("\"") + v + "\""; }
inline std::string testToString(bool v) { return v ? "true" : "false"; }
inline std::string testToString(int v) { return std::to_string(v); }
inline std::string testToString(unsigned v) { return std::to_string(v); }
inline std::string testToString(long v) { return std::to_string(v); }
inline std::string testToString(unsigned long v) { return std::to_string(v); }
inline std::string testToString(long long v) { return std::to_string(v); }
inline std::string testToString(unsigned long long v) { return std::to_string(v); }
inline std::string testToString(double v) { return std::to_string(v); }
inline std::string testToString(float v) { return std::to_string(v); }
