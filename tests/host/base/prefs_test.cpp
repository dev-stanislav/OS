#include "test.h"

#include <base/files.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <base/system.h>

#include <csignal>
#include <cstdlib>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace base;

static std::string userFile(const char* domain) { return homeDir() + "/Library/Preferences/" + domain + ".conf"; }
static bool ready(int fd, int ms)
{
    struct pollfd p = {fd, POLLIN, 0};
    return poll(&p, 1, ms) == 1;
}

TEST(prefs_basic)
{
    put(testRoot + "/Library/Preferences/look.conf", "# defaults\nmode = dark\n size=52 \nbroken\n = x\n");
    Prefs p("look");
    EQ(p.get("mode"), "dark");
    EQ(p.getInt("size", 1), 52);
    EQ(p.getInt("nothing", 9), 9);
    CHECK(!exists(userFile("look")));           // reading creates nothing
    CHECK(p.set("mode", "light"));
    CHECK(p.set("on", true) && p.set("ratio", 1.25) && p.set("count", -3));
    EQ(slurp(userFile("look")), "mode = light\non = true\nratio = 1.25\ncount = -3\n");
    Prefs q("look");
    EQ(q.get("mode"), "light");
    CHECK(q.getBool("on", false));
    EQ(q.getDouble("ratio", 0), 1.25);
    EQ(q.getInt("count", 0), -3);
    CHECK(p.remove("mode") && p.get("mode") == "dark" && p.has("mode"));
    CHECK(!p.set("bad key", "x") && !p.set("", "x") && !p.set("a=b", "x") && !p.set("#c", "x"));
    CHECK(p.set("text/plain", "editor"));
    CHECK(p.apply({{"m1", "1"}, {"m2", "2"}}, {"on", "none"}) && p.get("m2") == "2" && !p.has("on"));
    CHECK(!p.apply({{"m3", "1"}, {"b d", "2"}}) && !p.has("m3"));
    Prefs invalid("../../etc/passwd");
    CHECK(!invalid.set("a", "b") && !invalid.has("a") && invalid.watchFd() < 0);
    Prefs machine("look", rootPath("/"));
    CHECK(machine.set("size", 60) && machine.getInt("size", 0) == 60);
    CHECK(contains(slurp(testRoot + "/Library/Preferences/look.conf"), "# defaults\nmode = dark\nsize = 60\nbroken\n"));
    CHECK(p.reload() && p.getInt("size", 0) == 60 && !p.reload());
}

TEST(prefs_keeps_comments_and_odd_values)
{
    put(userFile("odd"), "# my notes\nb = 2\n\n# about a\na = 1\nc = \\q C:\\dir");
    Prefs p("odd");
    EQ(p.get("c"), "\\q C:\\dir");
    CHECK(p.set("a", 5) && p.set("b", "2"));
    EQ(slurp(userFile("odd")), "# my notes\nb = 2\n\n# about a\na = 5\nc = \\q C:\\dir\n");
    for (const char* text : {"", " ", " x ", "a\nb\r\n", "\\n", "\\", "# no comment", "a = b", "\t", "їжа\\s ", "c:\\new"}) {
        CHECK(p.set("v", text));
        EQ(Prefs("odd").get("v"), text);
    }
    std::vector<std::string> list = {"a,b", " lead", "trail ", "back\\slash", "\\", "x y", "line\nbreak", "ї"};
    CHECK(p.setList("l", list));
    CHECK(Prefs("odd").getList("l") == list);
    CHECK(p.set("l", " a , b,,c c , "));
    EQ(join(p.getList("l"), "|"), "a|b|c c");
    CHECK(p.setList("l", {}) && p.getList("l").empty());
}

// Many processes, one file: every key and every increment must survive.
TEST(prefs_concurrent_writers)
{
    constexpr int processes = 6, rounds = 25;
    pid_t pids[processes];
    for (int i = 0; i < processes; i++) {
        pids[i] = fork();
        if (pids[i]) continue;
        Prefs p("shared");
        bool ok = true;
        for (int k = 0; k < rounds; k++) {
            ok = p.set(format("p%d.%d", i, k).c_str(), k) && ok;
            ok = p.update("sum", [](std::string* v) {
                *v = format("%d", atoi(v->c_str()) + 1);
                return true;
            }) && ok;
        }
        _exit(ok ? 0 : 1);
    }
    for (pid_t pid : pids) {
        int status;
        waitpid(pid, &status, 0);
        EQ(status, 0);
    }
    Prefs p("shared");
    EQ(p.values().size(), size_t{processes * rounds + 1});
    EQ(p.getInt("sum", 0), processes * rounds);
}

TEST(prefs_crash_safety)
{
    Prefs p("crash");
    CHECK(p.set("fixed", std::string(20000, 'k')));
    for (int round = 0; round < 30; round++) {
        pid_t pid = fork();
        if (!pid)
            for (int k = 0;; k++) Prefs("crash").set("n", k);
        usleep(static_cast<useconds_t>(1000 + rand() % 8000));
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        p.reload();
        EQ(p.get("fixed").size(), size_t{20000});
        CHECK(p.set("after", round));           // the lock died with its owner
    }
}

TEST(prefs_watch)
{
    Prefs a("watched"), other("unrelated");
    int fd = a.watchFd();
    CHECK(fd >= 0 && other.watchFd() >= 0 && other.watchFd() != fd);
    CHECK(!ready(fd, 50));
    Prefs b("watched");
    CHECK(b.set("x", 1));
    CHECK(ready(fd, 2000) && a.reload());
    EQ(a.getInt("x", 0), 1);
    CHECK(!ready(other.watchFd(), 100));
    usleep(50000);
    a.reload();                                 // late events of the same change
    CHECK(!ready(fd, 100));

    // An editor that replaces the file, and one that writes into it.
    put(userFile("watched"), "x = 2\n");
    CHECK(ready(fd, 2000) && a.reload() && a.getInt("x", 0) == 2);
    if (FILE* f = fopen(userFile("watched").c_str(), "a")) fputs("y = 3\n", f), fclose(f);
    CHECK(ready(fd, 2000));
    usleep(50000);
    CHECK(a.reload() && a.getInt("y", 0) == 3);
    // Machine-wide defaults arrive through the same descriptor.
    CHECK(Prefs("watched", rootPath("/")).set("z", 4));
    CHECK(ready(fd, 2000));
    usleep(50000);
    CHECK(a.reload() && a.getInt("z", 0) == 4);

    // The directory disappears and comes back.
    runCommand({"rm", "-rf", homeDir() + "/Library"});
    CHECK(ready(fd, 2000));
    usleep(100000);
    CHECK(a.reload() && !a.has("x"));
    CHECK(Prefs("watched").set("x", 7));
    CHECK(ready(fd, 3000));
    usleep(50000);
    a.reload();
    EQ(a.getInt("x", 0), 7);
    for (int i = 0; i < 50; i++) Prefs("watched").watchFd();    // registration is undone
}

TEST(prefs_new_home)
{
    std::string home = testRoot + "/Users/fresh";
    Prefs p("appearance", home);
    CHECK(!p.has("mode"));
    CHECK(p.set("mode", "dark"));
    EQ(slurp(home + "/Library/Preferences/appearance.conf"), "mode = dark\n");
    // Root (as in this container) must not be led out of the home directory.
    if (geteuid() == 0) {
        std::string trap = testRoot + "/Users/trap";
        makeDirs(trap + "/Library/Preferences");
        put(testRoot + "/secret", "secret");
        symlink((testRoot + "/secret").c_str(), (trap + "/Library/Preferences/a.conf").c_str());
        CHECK(Prefs("a", trap).set("x", 1));
        EQ(slurp(testRoot + "/secret"), "secret");
    }
}
