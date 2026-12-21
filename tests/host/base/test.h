// A few lines of test framework: TEST(name) { CHECK(x); EQ(a, b); }
//   test [-v] [prefix]
#pragma once

#include <cstdio>
#include <string>
#include <vector>

struct TestCase {
    const char* name;
    void (*run)();
};
std::vector<TestCase>& allTests();
extern int failures;
// The root of a small MiniOS file system in a temporary directory (MINIOS_ROOT);
// $HOME is /Users/ann in it.
extern std::string testRoot;
void put(const std::string& path, const std::string& text, int mode = 0644);     // with parents
std::string slurp(const std::string& path);

struct TestRegistration {
    TestRegistration(const char* name, void (*run)()) { allTests().push_back({name, run}); }
};
#define TEST(name)                                                                       \
    static void test_##name();                                                           \
    static TestRegistration register_##name(#name, test_##name);                         \
    static void test_##name()

inline std::string show(const std::string& v) { return "\"" + v.substr(0, 2000) + "\""; }
inline std::string show(const char* v) { return show(std::string(v)); }
inline std::string show(bool v) { return v ? "true" : "false"; }
template <class T> std::string show(const T& v) { return std::to_string(v); }

inline void fail(const char* file, int line, const std::string& text)
{
    failures++;
    std::printf("%s:%d: %s\n", file, line, text.c_str());
}
#define CHECK(x) do { if (!(x)) fail(__FILE__, __LINE__, "failed: " #x); } while (0)
#define EQ(a, b)                                                                         \
    do {                                                                                 \
        const auto a_ = (a);                                                             \
        const auto b_ = (b);                                                             \
        if (!(a_ == b_))                                                                 \
            fail(__FILE__, __LINE__, std::string(#a) + " is " + show(a_) + ", not " + show(b_)); \
    } while (0)
