// Test runner: web/test [-v] [prefix...]
#include <sys/stat.h>

#include <cstring>

#include "test.h"

int g_failures = 0;
bool g_verbose = false;

std::vector<TestCase>& testRegistry() {
    static std::vector<TestCase> tests;
    return tests;
}

std::string readFile(const std::string& path, bool* ok) {
    std::string out;
    FILE* f = fopen(path.c_str(), "rb");
    if (ok) *ok = f != nullptr;
    if (!f) return out;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

bool writeFile(const std::string& path, std::string_view data) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    return fclose(f) == 0 && ok;
}

std::string outputDir() {
    mkdir("tests/out", 0755);
    mkdir("tests/out/web", 0755);
    return "tests/out/web";
}

int main(int argc, char** argv) {
    std::vector<const char*> prefixes;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) g_verbose = true;
        else prefixes.push_back(argv[i]);
    }
    int ran = 0, failed = 0;
    for (const TestCase& t : testRegistry()) {
        bool selected = prefixes.empty();
        for (const char* p : prefixes) selected = selected || !strncmp(t.name, p, strlen(p));
        if (!selected) continue;
        int before = g_failures;
        if (g_verbose) printf("  %s\n", t.name);
        t.run();
        ran++;
        if (g_failures != before) {
            failed++;
            printf("  FAILED %s\n", t.name);
        }
    }
    printf("web: %d tests, %d failed\n", ran, failed);
    return failed ? 1 : 0;
}
