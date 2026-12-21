#include "test.h"

#include <base/files.h>
#include <base/system.h>

#include <cstdlib>
#include <cstring>

#include <sys/stat.h>
#include <unistd.h>

int failures;
std::string testRoot;

std::vector<TestCase>& allTests()
{
    static std::vector<TestCase> tests;
    return tests;
}
void put(const std::string& path, const std::string& text, int mode)
{
    base::makeDirs(base::pathParent(path));
    if (!base::writeFile(path, text, mode)) fail(__FILE__, __LINE__, "cannot write " + path);
    chmod(path.c_str(), static_cast<mode_t>(mode));
}
std::string slurp(const std::string& path)
{
    std::string text;
    if (!base::readFile(path, &text)) return "<unreadable: " + path + ">";
    return text;
}

int main(int argc, char** argv)
{
    bool verbose = argc > 1 && !std::strcmp(argv[1], "-v");
    const char* prefix = argc > 1 + verbose ? argv[1 + verbose] : "";
    const char* tmp = std::getenv("TMPDIR");
    testRoot = std::string(tmp && *tmp ? tmp : "/tmp") + "/base-XXXXXX";
    if (!mkdtemp(testRoot.data())) return std::perror("mkdtemp"), 1;
    setenv("MINIOS_ROOT", testRoot.c_str(), 1);
    setenv("HOME", (testRoot + "/Users/ann").c_str(), 1);
    setenv("TZ", "UTC0", 1);
    setenv("LUMA_DISPLAY", (testRoot + "/none").c_str(), 1);

    int run = 0, broken = 0;
    for (const TestCase& t : allTests()) {
        if (std::strncmp(t.name, prefix, std::strlen(prefix))) continue;
        int before = failures;
        uint64_t start = base::nowMs();
        t.run();
        run++;
        broken += failures != before;
        if (verbose || failures != before)
            std::printf("%-4s %s (%d ms)\n", failures == before ? "ok" : "FAIL", t.name,
                        static_cast<int>(base::nowMs() - start));
    }
    base::runCommand({"rm", "-rf", testRoot});
    std::printf("%d tests, %d failed\n", run, broken);
    return broken != 0 || run == 0;
}
