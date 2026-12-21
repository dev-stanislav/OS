// Tests of lib/pkg and minipkg.  fixtures.py builds the packages with the same
// tools as the MiniOS build.
#include "lib/pkg/internal.h"

#include <base/system.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace pkg;
int minipkg_main(int argc, char** argv);
int json_main(int argc, char** argv);
extern "C" int lighthouse_main(int argc, char** argv);

static int failures;
static void fail(const char* file, int at, const std::string& text)
{
    printf("FAILED %s:%d: %s\n", file, at, text.c_str());
    failures++;
}
#define CHECK(x) do { if (!(x)) fail(__FILE__, __LINE__, #x); } while (0)
// The operation has to succeed, or to fail for the given reason.
#define OK(x) do { error.clear(); if (!(x)) fail(__FILE__, __LINE__, #x ": " + error); } while (0)
#define REFUSED(x, why) \
    do { \
        error.clear(); \
        if (x) fail(__FILE__, __LINE__, #x " succeeded"); \
        else if (error.find(why) == std::string::npos) fail(__FILE__, __LINE__, #x ": " + error); \
    } while (0)

static std::string work, root;          // `root` plays the root directory of MiniOS
static std::string error;
static std::vector<Change> changes;

static std::string slurp(const std::string& path)
{
    std::string text;
    return base::readFile(path, &text) ? text : "<missing>";
}
static void put(const std::string& path, const std::string& text)
{
    base::makeDirs(base::pathParent(path));
    if (!base::writeFile(path, text)) abort();
}
static std::string mpk(const std::string& name) { return work + "/" + name + ".mpk"; }
static void useRepository(const std::string& name)
{
    put(root + "/Library/Packages/repositories.json",
        "{\"repositories\":[{\"name\":\"" + name + "\",\"url\":\"" + work + "/" + name + "\"}]}");
}
static void reset(const std::string& repository = "")
{
    removeTree(root + "/Library");
    removeTree(root + "/Applications");
    base::makeDirs(root + "/Library/Packages");
    base::makeDirs(root + "/Applications");
    if (!repository.empty()) useRepository(repository);
}
static bool install(const std::vector<std::string>& what, const Options& o = {})
{
    return Manager().install(what, o, &changes, &error);
}
static bool upgrade(const std::vector<std::string>& what, const Options& o = {})
{
    return Manager().upgrade(what, o, &changes, &error);
}
static bool removePackages(const std::vector<std::string>& what)
{
    return Manager().remove(what, {}, &changes, &error);
}
static bool rollback(const std::string& id) { return Manager().rollback(id, {}, &changes, &error); }

// Every installed package with version, what the tree holds, and what is broken.
static std::string state()
{
    std::string text;
    Manager m;
    for (const Installed& i : m.installed()) {
        std::vector<std::string> problems;
        text += i.manifest.id + "=" + i.manifest.version + (i.requested ? "" : "(auto)") +
                (i.previousVersion.empty() ? "" : "<" + i.previousVersion);
        if (!m.verify(i.manifest.id, &problems, &error)) text += " UNREADABLE";
        for (const std::string& p : problems) text += " BROKEN:" + p;
        text += "\n";
    }
    std::function<void(const std::string&)> walk = [&](const std::string& path) {
        std::vector<base::DirEntry> entries;
        base::listDir(root + path, &entries, true, false);
        for (const base::DirEntry& e : entries) {
            std::string name = path + "/" + e.name;
            if (name == "/Library/Packages/.lock" || name == "/Library/Packages/.cache" ||
                name == "/Library/Packages/db" || name == "/Library/Packages/repositories.json")
                continue;
            if (S_ISDIR(e.st.st_mode)) walk(name);
            else if (S_ISLNK(e.st.st_mode)) text += name + " link\n";
            else text += name + (e.name == "record.json" ? "" : " " + fileHash(root + name).substr(0, 8)) + "\n";
        }
    };
    walk("/Library");
    walk("/Applications");
    return text;
}
static std::string versions()           // short form: "game 1.1.0, lib 2.0.0"
{
    std::string text;
    for (const Installed& i : Manager().installed())
        text += (text.empty() ? "" : ", ") + i.manifest.id + " " + i.manifest.version;
    return text;
}
static void expectVersions(const char* file, int at, const std::string& want)
{
    if (versions() != want) fail(file, at, "installed: " + versions() + "; expected: " + want);
    if (state().find("BROKEN") != std::string::npos) fail(file, at, state());
}
#define VERSIONS(want) expectVersions(__FILE__, __LINE__, want)

static void testVersions()
{
    auto v = [](const char* t) {
        Version x;
        if (!Version::parse(t, &x)) printf("cannot parse %s\n", t), failures++;
        return x;
    };
    const char* order[] = {"0.9", "1.0.0-alpha", "1.0.0-alpha.1", "1.0.0-alpha.beta", "1.0.0-beta",
                           "1.0.0-beta.2", "1.0.0-beta.11", "1.0.0-rc.1", "1", "1.0.1", "1.2", "1.10.0", "2.0.0"};
    for (size_t i = 0; i < std::size(order); i++)
        for (size_t k = 0; k < std::size(order); k++) {
            int c = compare(v(order[i]), v(order[k]));
            CHECK((c > 0) == (i > k) && (c < 0) == (i < k));
        }
    CHECK(compare(v("1.0.0+a"), v("1.0.0+b")) == 0 && v("1.2").str() == "1.2.0");
    CHECK(v("1.0.0-x.7").str() == "1.0.0-x.7");
    Version x;
    for (const char* bad : {"", "a", "1.", ".1", "1.2.3.4", "01", "1.02", "1.0.0-", "1.0.0-01", "1.x", "*",
                            "-1", "1 ", "1.0.0-a..b", "9999999999", "1.0-beta"})
        CHECK(!Version::parse(bad, &x));

    struct { const char *range, *yes, *no; } ranges[] = {
        {"*", "0.0.1 5", "1.0.0-a"}, {"1.2", "1.2.0 1.2.9", "1.1.9 1.3"}, {"1", "1.0 1.9.9", "0.9 2"},
        {"1.x", "1.5", "2.0"}, {"=1.2.3", "1.2.3", "1.2.4"}, {"1.2.3", "1.2.3", "1.2.4 1.2.2"},
        {"^1.2.3", "1.2.3 1.9", "1.2.2 2.0.0 2.0.0-a"}, {"^0.2.3", "0.2.3 0.2.9", "0.3.0 0.2.2"},
        {"^0.0.3", "0.0.3", "0.0.4"}, {"^0", "0.9.9", "1.0"}, {"~1.2.3", "1.2.3 1.2.10", "1.3.0"},
        {"~1", "1.9", "2.0"}, {">=1.2 <2", "1.2 1.99.1", "1.1 2"}, {"> 1.2", "1.3", "1.2.5"},
        {"<=1.2", "1.2.9", "1.3"}, {"<=1.2.3", "1.2.3", "1.2.4"}, {">1.2.3", "1.2.4", "1.2.3"},
        {"^1 || ^3", "1.5 3.1", "2.0"}, {">=1.0.0-beta", "1.0.0-rc.1 1.0.0 2.0", "1.0.0-alpha 2.0.0-rc.1"}};
    for (const auto& r : ranges) {
        Range range;
        CHECK(Range::parse(r.range, &range));
        for (const std::string& t : base::split(r.yes, ' '))
            if (!range.matches(v(t.c_str()))) fail(__FILE__, __LINE__, t + " should match " + r.range);
        for (const std::string& t : base::split(r.no, ' '))
            if (range.matches(v(t.c_str()))) fail(__FILE__, __LINE__, t + " should not match " + r.range);
    }
    Range range;
    for (const char* bad : {"", "||", "1 ||", ">", "abc", "^x.1", ">*", "1.2.3.4", "= ", "^^1"})
        CHECK(!Range::parse(bad, &range));
    for (const char* bad : {"", "db", "A", "a/b", "..", ".a", "a.", "a..b", "-a", "a b"}) CHECK(!validId(bad));
    CHECK(validId("a") && validId("text-tools2") && validId("org.example_x"));
}

static void testFiles()
{
    reset();
    OK(install({mpk("lib-1.0.0")}));
    CHECK(changes.size() == 1 && changes[0].kind == Change::Install && changes[0].trust == "signed");
    VERSIONS("lib 1.0.0");
    CHECK(slurp(root + "/Library/Packages/lib/data.txt") == "lib 1.0.0\n");
    OK(install({mpk("tool-1.0.0"), mpk("game-1.0.0")}));
    VERSIONS("game 1.0.0, lib 1.0.0, tool 1.0.0");
    CHECK(slurp(root + "/Library/Commands/hello") == "#!hello 1" && slurp(root + "/Library/Commands/hi") == "#!hello 1");
    struct stat st;
    CHECK(stat((root + "/Library/Commands/hello").c_str(), &st) == 0 && (st.st_mode & 07777) == 0755);
    CHECK(stat((root + "/Library/Packages/tool/share/text").c_str(), &st) == 0 && (st.st_mode & 07777) == 0644);
    CHECK(stat((root + "/Applications/game.miniapp/game").c_str(), &st) == 0 && (st.st_mode & 0100));
    Installed i;
    CHECK(Manager().find("tool", &i) && i.keyName == "Key of main" && i.source == "file" && i.requested);

    // Dependencies protect a package; the whole group can go.
    REFUSED(removePackages({"lib"}), "is needed by game");
    REFUSED(removePackages({"lib", "game"}), "is needed by tool");
    REFUSED(removePackages({"nothing"}), "not installed");
    // Upgrades take the installed dependents into account.
    REFUSED(install({mpk("lib-2.0.0")}), "the installed tool 1.0.0 needs lib ^1.0, not 2.0.0");
    OK(install({mpk("lib-2.0.0"), mpk("tool-2.0.0")}));
    VERSIONS("game 1.0.0, lib 2.0.0, tool 2.0.0");
    CHECK(slurp(root + "/Library/Commands/hello") == "#!hello 2" && !lexists(root + "/Library/Commands/hi"));
    CHECK(!lexists(root + "/Library/Packages/lib/sub"));
    REFUSED(install({mpk("lib-1.0.0")}), "2.0.0");
    REFUSED(rollback("lib"), "tool 2.0.0 needs lib >=2, not 1.0.0");
    REFUSED(rollback("tool"), "needs lib ^1.0");
    REFUSED(rollback("game"), "no previous version");
    OK(removePackages({"tool"}));
    CHECK(!lexists(root + "/Library/Commands/hello") && !lexists(root + "/Library/Packages/.previous/tool"));
    OK(rollback("lib"));
    VERSIONS("game 1.0.0, lib 1.0.0");
    CHECK(changes[0].kind == Change::Downgrade && slurp(root + "/Library/Packages/lib/sub/more.txt").size() == 2500);
    OK(rollback("lib"));                        // and forward again
    VERSIONS("game 1.0.0, lib 2.0.0");
    Options down;
    down.allowDowngrade = true;
    OK(install({mpk("lib-1.1.0")}, down));
    CHECK(changes[0].kind == Change::Downgrade);
    OK(install({mpk("lib-1.1.0")}));
    CHECK(changes.size() == 1 && changes[0].kind == Change::Reinstall);
    CHECK(Manager().find("lib", &i) && i.previousVersion == "2.0.0");       // not lost by that
    OK(removePackages({"game", "lib"}));
    CHECK(versions().empty() && state().empty());

    // Something else lives at the destination.
    put(root + "/Applications/game.miniapp/app.json", "system");
    OK(install({mpk("lib-1.0.0")}));
    REFUSED(install({mpk("game-1.0.0")}), "does not belong to a package");
    CHECK(slurp(root + "/Applications/game.miniapp/app.json") == "system");

    // verify() sees every kind of damage; reinstalling repairs it.
    reset();
    OK(install({mpk("lib-1.0.0"), mpk("tool-1.0.0")}));
    std::string lib = root + "/Library/Packages/lib/";
    put(lib + "data.txt", "changed!!\n");
    put(lib + "extra", "extra");
    unlink((lib + "sub/more.txt").c_str());
    chmod((root + "/Library/Packages/tool/bin/hello").c_str(), 04755);
    unlink((root + "/Library/Commands/hi").c_str());
    std::vector<std::string> problems;
    OK(Manager().verify("lib", &problems, &error));
    CHECK(problems.size() == 3);
    OK(Manager().verify("tool", &problems, &error));
    CHECK(problems.size() == 2);
    OK(install({mpk("lib-1.0.0"), mpk("tool-1.0.0")}));
    VERSIONS("lib 1.0.0, tool 1.0.0");
}

static void testTrust()
{
    reset();
    std::string before = state();
    Options loose;
    loose.allowUnsigned = true;
    REFUSED(install({mpk("unsigned-1.0.0")}), "unsigned");
    REFUSED(install({mpk("strange-1.0.0")}), "unknown key");
    REFUSED(install({mpk("tampered-manifest")}), "wrong signature");
    REFUSED(install({mpk("swapped-key")}), "wrong signature");
    REFUSED(install({mpk("tampered-payload")}), "was modified");
    REFUSED(install({mpk("tampered-payload")}, loose), "was modified");
    REFUSED(install({mpk("extra-file")}), "not listed");
    REFUSED(install({mpk("extra-meta")}), "not listed");
    REFUSED(install({mpk("missing-file")}), "missing");
    for (const char* name : {"bad-id", "bad-path", "bad-command", "bad-mode", "bad-type"})
        REFUSED(install({mpk(name)}), "damaged manifest");
    REFUSED(install({mpk("foreign-64")}), "made for x86_64");
    REFUSED(install({mpk("future-1.0.0")}), "needs MiniOS 9.0.0");
    REFUSED(install({mpk("shadow-1.0.0")}), "belongs to the system");
    REFUSED(install({mpk("does-not-exist")}), "No such file");
    REFUSED(install({work + "/main.key"}), "not a");
    CHECK(state() == before);
    OK(install({mpk("unsigned-1.0.0")}, loose));
    Installed i;
    CHECK(Manager().find("unsigned", &i) && i.trust == "unsigned" && changes[0].trust == "unsigned");
    Package p;
    OK(openPackage(mpk("tampered-payload"), &p, &error));
    REFUSED(verifyPackage(p, &error), "modified");
    OK(openPackage(mpk("lib-1.0.0"), &p, &error) && verifyPackage(p, &error));
    // Truncated and mangled files.
    std::string good = slurp(mpk("tool-1.0.0")), bad = mpk("mangled");
    uint32_t seed = 99;
    auto rnd = [&] { return (seed = seed * 1664525u + 1013904223u) >> 8; };
    for (int k = 0; k < 400; k++) {
        std::string s = good;
        if (k % 4 == 0) s.resize(rnd() % s.size());
        else for (uint32_t n = 0; n <= rnd() % 3; n++) s[rnd() % s.size()] = static_cast<char>(rnd());
        put(bad, s);
        if (openPackage(bad, &p, &error) && verifyPackage(p, &error)) CHECK(p.manifest.id == "tool");
    }
}

static void testRepositories()
{
    reset();
    CHECK(Manager().repositories().empty());
    REFUSED(install({"lib"}), "no such package");
    Manager m;
    OK(m.setRepositories({{"repo", work + "/repo", true}}, &error));
    REFUSED(m.setRepositories({{"a", "relative/path", true}}, &error), "expected");
    REFUSED(m.setRepositories({{"a", work, true}, {"a", work, true}}, &error), "exists already");
    CHECK(m.load() && m.warnings().empty());
    Available a;
    CHECK(m.newest("game", &a) && a.manifest.version == "1.1.0" && m.versions("game").size() == 3);
    CHECK(!m.newest("future", &a) && m.newest("foreign", &a) && a.manifest.version == "1.0.0");
    CHECK(m.versions("game")[2].icon.find("<svg") == 0);
    CHECK(m.search("package LIB").size() == 1 && m.search("nothing like this").empty());

    OK(install({"tool@1.0.0"}));
    VERSIONS("lib 1.1.0, tool 1.0.0");
    CHECK(changes.size() == 2 && changes[0].id == "lib" && changes[0].automatic && !changes[1].automatic);
    Installed i;
    CHECK(Manager().find("lib", &i) && !i.requested && i.source == "repo");
    OK(install({"lib"}));                       // now wanted for itself
    CHECK(Manager().find("lib", &i) && i.requested);
    Options dry;
    dry.dryRun = true;
    std::string before = state();
    OK(upgrade({}, dry));
    CHECK(changes.size() == 2 && state() == before);
    Manager u;
    u.load();
    CHECK(u.updates().size() == 2);
    REFUSED(upgrade({"game"}), "not installed");
    OK(upgrade({}));
    VERSIONS("lib 2.0.0, tool 2.0.0");
    OK(upgrade({}));
    CHECK(changes.empty());

    // One package holds another back: the rest is upgraded, with a warning.
    reset("repo");
    OK(install({"old-friend", "game@1.0.0"}));
    VERSIONS("game 1.0.0, lib 1.0.0, old-friend 1.0.0");
    Manager all;
    OK(all.upgrade({}, {}, &changes, &error));
    VERSIONS("game 1.1.0, lib 1.0.0, old-friend 1.0.0");
    REFUSED(install({"tool@2"}), "conflict: ");
    CHECK(error.find("old-friend 1.0.0 needs lib ~1.0.0") != std::string::npos);
    OK(install({"game@2.0.0-beta.1"}));
    OK(upgrade({}));
    VERSIONS("game 2.0.0-beta.1, lib 1.0.0, old-friend 1.0.0");

    reset("repo");
    REFUSED(install({"ring-a"}), "ring-a -> ring-b -> ring-c -> ring-a");
    REFUSED(install({"lonely"}), "lonely 1.0.0 needs nowhere ^3, which is in no repository");
    REFUSED(install({"lib@^7"}), "no version fits (available: 2.0.0, 1.1.0, 1.0.0)");
    REFUSED(install({"clash"}), "conflict: ");
    CHECK(error.find("lib ^2") != std::string::npos && error.find("lib ^1.0") != std::string::npos);
    OK(install({"combo"}));                     // needs an older "picky"
    VERSIONS("combo 1.0.0, lib 2.0.0, picky 1.0.0, wants-two 1.0.0");
    OK(install({"tool"}));
    REFUSED(install({"steal"}), "the command hello belongs to tool");
    REFUSED(install({"Bad Name"}), "expected a package name");

    // Repositories that cannot be trusted.
    for (const char* name : {"repo-stranger", "repo-edited", "missing"}) {
        reset(name);
        Manager bad;
        CHECK(!bad.load() && bad.warnings().size() == 1 && bad.available().empty());
    }
    reset("repo-swapped");
    REFUSED(install({"lib"}), "differs from the signed index");
    reset("repo-second");
    OK(install({"lib"}));
    CHECK(Manager().find("lib", &i) && i.keyName == "Key of main");

    // Cancelling while unpacking changes nothing.
    reset("repo");
    before = state();
    Options cancel;
    cancel.onProgress = [](const Event& e) { return strcmp(e.stage, "unpack") != 0; };
    REFUSED(install({"tool"}, cancel), "cancelled");
    CHECK(state() == before);
    cancel.onProgress = [](const Event& e) { return strcmp(e.stage, "install") != 0; };
    REFUSED(install({"tool"}, cancel), "cancelled");
    CHECK(state() == before);

    // Two at once: the second one waits for the lock and gives up.
    int lock = open((root + "/Library/Packages/.lock").c_str(), O_RDWR);
    CHECK(lock >= 0 && flock(lock, LOCK_EX) == 0);
    REFUSED(install({"tool"}), "another installation");
    close(lock);

    // The system repository is used without any configuration.
    reset();
    base::makeDirs(root + "/System/Library");
    base::runCommand({"cp", "-r", work + "/repo-old", root + kSystemRepository});
    OK(install({"tool"}));
    VERSIONS("lib 1.0.0, tool 1.0.0");
    removeTree(root + kSystemRepository);
}

// A repository on a web server, with everything that can go wrong between two visits.
struct WebServer {
    pid_t pid = -1;
    std::string url;
    bool start(const std::string& directory)
    {
        int fds[2];
        char line[64] = "";
        if (pipe(fds) < 0) return false;
        fflush(stdout);
        pid = fork();
        if (pid == 0) {
            dup2(fds[1], 1);
            close(fds[0]);
            execlp("python3", "python3", "tests/host/pkg/webserver.py", directory.c_str(), nullptr);
            _exit(127);
        }
        close(fds[1]);
        FILE* f = fdopen(fds[0], "r");
        bool ok = fgets(line, sizeof(line), f);
        fclose(f);
        url = "http://127.0.0.1:" + std::to_string(atoi(line));
        return ok && atoi(line) > 0;
    }
    void stop()
    {
        if (pid > 0) kill(pid, SIGTERM), waitpid(pid, nullptr, 0);
        pid = -1;
    }
    ~WebServer() { stop(); }
};
static bool warned(const Manager& m, const char* what)
{
    for (const std::string& w : m.warnings())
        if (w.find(what) != std::string::npos) return true;
    return false;
}
static void testHttp()
{
    std::string www = work + "/www";
    auto publish = [&](const std::string& name) {
        removeTree(www);
        base::runCommand({"cp", "-r", work + "/" + name, www});
    };
    publish("repo-old");
    WebServer server;
    if (!server.start(www)) return fail(__FILE__, __LINE__, "no web server");
    reset();
    OK(Manager().setRepositories({{"web", server.url + "/", true}}, &error));
    {
        Manager m;
        CHECK(m.load() && m.warnings().empty() && m.versions("tool").size() == 1);
    }
    uint64_t downloaded = 0;
    Options o;
    o.onProgress = [&](const Event& e) {
        if (!strcmp(e.stage, "download")) downloaded = std::max(downloaded, e.done);
        return true;
    };
    OK(install({"tool"}, o));
    VERSIONS("lib 1.0.0, tool 1.0.0");
    CHECK(downloaded > 100);

    // The stored index is used for some hours; "update" asks again.
    publish("repo");
    Manager m;
    CHECK(m.load() && m.versions("tool").size() == 1);
    CHECK(m.load(true) && m.versions("tool").size() == 2 && m.warnings().empty());
    OK(upgrade({"tool"}));
    VERSIONS("lib 2.0.0, tool 2.0.0");

    // Properly signed, but from the past: could hide an update.
    publish("repo-second");
    CHECK(m.load(true) && warned(m, "older index") && m.versions("tool").size() == 2);
    publish("repo-stranger");
    CHECK(m.load(true) && warned(m, "refused") && m.versions("tool").size() == 2);
    publish("repo-edited");
    CHECK(m.load(true) && warned(m, "refused") && m.versions("tool").size() == 2);
    removeTree(www + "/index.json");
    CHECK(m.load(true) && warned(m, "HTTP 404") && m.versions("tool").size() == 2);

    // Files that differ from the index: another one, an endless one, none, half of one.
    std::string before;
    auto refused = [&](const char* why) {
        reset();
        OK(Manager().setRepositories({{"web", server.url, true}}, &error));
        before = state();
        REFUSED(install({"lib"}), why);
        CHECK(state() == before);
    };
    publish("repo-swapped");
    refused("differs from the signed index");
    publish("repo-old");
    put(www + "/lib-1.0.0-any.mpk", std::string(3 << 20, 'x'));
    refused("");
    unlink((www + "/lib-1.0.0-any.mpk").c_str());
    refused("download failed: ");
    put(www + "/lib-1.0.0-any.mpk", slurp(mpk("lib-1.0.0")).substr(0, 300));
    refused("differs from the signed index");
    publish("repo-old");
    int calls = 0;
    o.onProgress = [&](const Event&) { return ++calls < 2; };
    REFUSED(install({"tool"}, o), "cancelled");

    // Without a connection: what was downloaded before still works.
    OK(install({"tool"}));
    OK(removePackages({"tool"}));
    server.stop();
    OK(install({"tool"}));
    Manager offline;
    CHECK(offline.load(true) && warned(offline, "stored index is used"));
    OK(offline.clean(&error));
    REFUSED(install({"game"}), "download failed: ");
    reset();
    OK(Manager().setRepositories({{"web", server.url, true}}, &error));
    REFUSED(install({"tool"}), "tool");
}

// --- Crashes -----------------------------------------------------------------------------
static int stepsLeft;
static void crashingStep(const char*)
{
    if (--stepsLeft == 0) _exit(77);
}
// Runs `f` in a child that dies before step n.  True when it died.
static bool dies(int n, const std::function<bool()>& f)
{
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        stepsLeft = n;
        stepHook = crashingStep;
        if (!f()) {
            printf("operation failed: %s\n", error.c_str());
            fflush(stdout);
            _exit(1);
        }
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || (WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != 77))
        fail(__FILE__, __LINE__, "the child ended with status " + std::to_string(status));
    return WIFEXITED(status) && WEXITSTATUS(status) == 77;
}
static bool recover()
{
    std::string what;
    return Manager().recover(&what, &error);
}

static void crashEverywhere(const char* name, const std::vector<std::vector<std::string>>& setup,
                            const std::function<bool()>& operation)
{
    std::string saved = work + "/saved";
    reset();
    for (const auto& files : setup) OK(install(files));
    std::string before = state();
    removeTree(saved);
    base::makeDirs(saved);
    auto copy = [](const std::string& from, const std::string& to) {
        for (const char* d : {"/Library", "/Applications"}) {
            removeTree(to + d);
            base::runCommand({"cp", "-a", from + d, to + d});
        }
    };
    copy(root, saved);
    OK(operation());
    std::string after = state();
    CHECK(before != after);
    int points = 0, old = 0;
    for (int n = 1;; n++) {
        copy(saved, root);
        if (!dies(n, operation)) break;
        points++;
        // The recovery itself may be interrupted as well.
        for (int k = 1 + n % 3; dies(k, recover); k += 3) {}
        OK(recover());
        std::string now = state();
        old += now == before;
        if (now != before && now != after)
            fail(__FILE__, __LINE__, std::string(name) + ", step " + std::to_string(n) + ":\n" + now +
                 "-- before:\n" + before + "-- after:\n" + after);
        if (lexists(root + kJournal) || lexists(root + kStaging)) fail(__FILE__, __LINE__, "leftovers");
        OK(operation() || now == after);        // and everything still works
        if (now == before) CHECK(state() == after);
    }
    CHECK(state() == after && points >= 6 && old >= 1);
    printf("  %s: %d crash points\n", name, points);
}

static void testCrashes()
{
    crashEverywhere("install", {}, [] { return install({mpk("lib-1.0.0"), mpk("tool-1.0.0"), mpk("game-1.0.0")}); });
    crashEverywhere("upgrade", {{mpk("lib-1.0.0"), mpk("tool-1.0.0")}},
                    [] { return install({mpk("lib-2.0.0"), mpk("tool-2.0.0")}); });
    crashEverywhere("second upgrade", {{mpk("lib-1.0.0")}, {mpk("lib-1.1.0")}},
                    [] { return install({mpk("lib-2.0.0")}); });
    crashEverywhere("remove", {{mpk("lib-1.0.0")}, {mpk("lib-1.1.0"), mpk("tool-1.0.0")}},
                    [] { return removePackages({"lib", "tool"}); });
    crashEverywhere("rollback", {{mpk("game-1.0.0"), mpk("lib-1.0.0")}, {mpk("game-1.1.0")}},
                    [] { return rollback("game"); });

    // An error instead of a crash: the directory for commands is a file.
    reset();
    OK(install({mpk("lib-1.0.0")}));
    put(root + "/Library/Commands", "in the way");
    std::string before = state();
    REFUSED(install({mpk("lib-1.1.0"), mpk("tool-1.0.0")}), "Commands");
    CHECK(state() == before);
    CHECK(!lexists(root + kJournal) && !lexists(root + kStaging));
    // A damaged journal is reported once and moved out of the way.
    put(root + kJournal, "{\"operations\":[{\"kind\":0,\"id\":\"lib\",\"target\":\"/System\"}]}");
    REFUSED(install({mpk("lib-1.1.0")}), "journal is damaged");
    OK(install({mpk("lib-1.1.0")}));
}

// --- The command ----------------------------------------------------------------------------
static int execute(int (*program)(int, char**), std::vector<std::string> args, const std::string& input,
                   std::string* output)
{
    put(work + "/input", input);
    std::string file = work + "/output";
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        int fd = open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        dup2(fd, 1);
        dup2(fd, 2);
        close(0);
        open((work + "/input").c_str(), O_RDONLY);
        args.insert(args.begin(), "test");
        std::vector<char*> argv;
        for (std::string& a : args) argv.push_back(&a[0]);
        argv.push_back(nullptr);
        int status = program(static_cast<int>(argv.size()) - 1, argv.data());
        fflush(stdout);
        _exit(status);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    *output = slurp(file);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
static int command(const std::vector<std::string>& args, std::string* output)
{
    return execute(minipkg_main, args, "", output);
}
static base::Json lastLine(const std::string& output, size_t* progress = nullptr)
{
    base::Json last;
    for (const std::string& line : base::split(output, '\n', false)) {
        CHECK(base::Json::parse(line, &last));
        if (progress) *progress += last["event"].asString() == "progress";
    }
    CHECK(last["event"].asString() == "result");
    return last;
}

static void testCommand()
{
    std::string out;
    reset("repo");
    CHECK(command({}, &out) == 2 && command({"--nonsense"}, &out) == 2 && command({"help"}, &out) == 0);
    CHECK(command({"list"}, &out) == 0 && out == "No packages are installed.\n");
    CHECK(command({"install", "tool", "-n"}, &out) == 0 && out.find("needed by another package") != std::string::npos);
    CHECK(versions().empty());
    CHECK(command({"install", "tool"}, &out) == 0 && out.find("install    tool 2.0.0") != std::string::npos);
    CHECK(command({"list"}, &out) == 0 && out.find("tool  2.0.0  Package tool") != std::string::npos);
    CHECK(command({"info", "game"}, &out) == 0 && out.find("Needs") != std::string::npos);
    CHECK(command({"info", mpk("lib-1.0.0")}, &out) == 0 && out.find("signed by Key of main") != std::string::npos);
    CHECK(command({"files", "tool"}, &out) == 0 && out.find("/Library/Packages/tool/bin/hello\n") != std::string::npos);
    CHECK(command({"remove", "lib"}, &out) == 1 && out == "minipkg: lib: is needed by tool 2.0.0\n");
    CHECK(command({"verify"}, &out) == 0 && out == "lib: intact\ntool: intact\n");
    put(root + "/Library/Packages/lib/data.txt", "x");
    CHECK(command({"verify", "lib"}, &out) == 1);
    CHECK(command({"install", mpk("unsigned-1.0.0")}, &out) == 1 && out.find("unsigned") != std::string::npos);
    CHECK(command({"--allow-unsigned", "install", mpk("unsigned-1.0.0")}, &out) == 0 &&
          out.find("WARNING: unsigned") != std::string::npos);

    size_t progress = 0;
    CHECK(command({"--json", "install", "game"}, &out) == 0);
    base::Json j = lastLine(out, &progress);
    CHECK(progress >= 2 && j["ok"].asBool() && j["changes"].items()[0]["to"].asString() == "1.1.0");
    CHECK(command({"--json", "remove", "lib"}, &out) == 1);
    j = lastLine(out);
    CHECK(!j["ok"].asBool(true) && j["error"].asString().find("needed") != std::string::npos);
    CHECK(command({"--json", "search", "game"}, &out) == 0);
    j = lastLine(out);
    CHECK(j["packages"].size() == 1 && j["packages"].items()[0]["installed"].asString() == "1.1.0");
    CHECK(command({"--json", "list"}, &out) == 0 && lastLine(out)["packages"].size() == 4);
    CHECK(command({"--json", "list", "--updates"}, &out) == 0 && lastLine(out)["updates"].size() == 0);
    CHECK(command({"--json", "info", "tool"}, &out) == 0 &&
          lastLine(out)["package"]["commands"].strings()[0] == "hello");
    CHECK(command({"repo", "add", "second", work + "/repo-second"}, &out) == 0);
    CHECK(command({"repo", "disable", "repo"}, &out) == 0);
    CHECK(command({"repo"}, &out) == 0 && out.find("(disabled)") != std::string::npos);
    CHECK(command({"update"}, &out) == 0 && out == "1 packages available.\n");
    CHECK(command({"repo", "remove", "second"}, &out) == 0 && command({"repo", "remove", "x"}, &out) == 1);
    CHECK(command({"clean"}, &out) == 0 && command({"recover"}, &out) == 0 && out.empty());

    if (geteuid() == 0) {               // other users may look, but not touch
        base::runCommand({"chmod", "-R", "a+rX", work});
        CHECK(chmod(work.c_str(), 0755) == 0);
        pid_t pid = fork();
        if (pid == 0) {
            // Relative, because $TMPDIR may be in a private directory.
            if (chdir(root.c_str()) < 0 || setenv("MINIOS_ROOT", ".", 1) < 0) _exit(9);
            if (setgid(65534) < 0 || setuid(65534) < 0) _exit(9);
            bool good = !install({"foreign"}) && error.find("administrator") != std::string::npos &&
                        !Manager().installed().empty();
            if (!good) puts(error.c_str()), fflush(stdout);
            _exit(good ? 0 : 1);
        }
        int status;
        waitpid(pid, &status, 0);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
}

// --- The programs of the sample packages -----------------------------------------------------
static void testSamples()
{
    std::string out;
    reset("samples");
    OK(install({"json", "lighthouse", "wallpapers-ridge"}));
    VERSIONS("json 1.0.0, lighthouse 1.0.0, wallpapers-ridge 1.0.0");
    CHECK(slurp(root + "/Library/Commands/json") == "program json");
    CHECK(slurp(root + "/Library/Commands/lighthouse") == "program lighthouse");
    CHECK(slurp(root + "/Library/Packages/wallpapers-ridge/Wallpapers/thumbnails/drift-dark.png").find("PNG") == 1);
    Manager m;
    m.load();
    for (const Available& a : m.available()) CHECK(a.icon.find("<svg") == 0 && !a.manifest.description.empty());
    CHECK(m.search("games").size() == 1 && m.search("wallpaper night").size() == 1);
    auto json = [&](std::vector<std::string> args, const std::string& input, const std::string& want, int status = 0) {
        int got = execute(json_main, args, input, &out);
        if (got != status || out != want)
            fail(__FILE__, __LINE__, "json " + base::join(args, " ") + ": " + std::to_string(got) + " " + out);
    };
    const std::string doc = "{\"a\":[1,{\"b\":\"x y\"},null],\"c d\":true,\"e\":{}}";
    json({}, doc, "{\n  \"a\": [\n    1,\n    {\n      \"b\": \"x y\"\n    },\n    null\n  ],\n"
                  "  \"c d\": true,\n  \"e\": {}\n}\n");
    json({"-c", "."}, doc, doc + "\n");
    json({"-c", ".a"}, doc, "[1,{\"b\":\"x y\"},null]\n");
    json({".a[1].b"}, doc, "\"x y\"\n");
    json({"-r", ".a[-2].b"}, doc, "x y\n");
    json({".\"c d\""}, doc, "true\n");
    json({"-c", ".a[]"}, doc, "1\n{\"b\":\"x y\"}\nnull\n");
    json({".a[7]"}, doc, "", 1);
    json({".missing"}, doc, "", 1);
    json({"-k"}, doc, "a\nc d\ne\n");
    json({"-l", ".a"}, doc, "3\n");
    json({"-c", "-s", "5", ".a[1].b"}, doc, "{\"a\":[1,{\"b\":5},null],\"c d\":true,\"e\":{}}\n");
    json({"-c", "-s", "plain", ".e.new.deep"}, doc,
         "{\"a\":[1,{\"b\":\"x y\"},null],\"c d\":true,\"e\":{\"new\":{\"deep\":\"plain\"}}}\n");
    json({"-c", "-s", "4", ".a[3]"}, doc, "{\"a\":[1,{\"b\":\"x y\"},null,4],\"c d\":true,\"e\":{}}\n");
    json({"-c", "-s", "4", ".a[5]"}, doc, "", 1);
    json({"-C", "-c", ".a[0]"}, doc, "\033[33m1\033[0m\n");
    CHECK(execute(json_main, {}, "{\"a\": \n oops}", &out) == 2 && out.find("standard input: ") != std::string::npos);
    CHECK(execute(json_main, {"..x"}, doc, &out) == 2 && execute(json_main, {".", "/missing"}, "", &out) == 2);
    CHECK(execute(json_main, {".id", "packages/json/package.json"}, "", &out) == 0 && out == "\"json\"\n");

    // The game can be won, continues where it was saved, and survives nonsense.
    const std::string first = "take boathook\nn\nw\ntake all\nread logbook\nlight the lantern\nd\ntake can\nup\ne\n"
        "n\ntake cloth\ns\ns\ne\nx pool\ntake key\nreach\nin\ntake crank\nout\nw\nn\ne\nsave\nquit\n";
    const std::string second = "restore\nunlock door with key\nin\nfill the can\nup\nup\nwind clockwork\nup\n"
        "light lamp\npour oil into the lamp\nlight lamp\nwipe lens with cloth\nlight lamp with match\n";
    CHECK(execute(lighthouse_main, {}, first, &out) == 0 && out.find("Saved.") != std::string::npos);
    CHECK(execute(lighthouse_main, {}, second, &out) == 0 &&
          out.find("100 of 100 points") != std::string::npos && out.find("Principal keeper") != std::string::npos);
    put(root + "/Library/Application Support/lighthouse/save.txt", "lighthouse 1\n99\n-5\n");
    std::string noise = "restore\n";
    for (int i = 0; i < 4000; i++) {
        static const char* const words[] = {"take", "use", "go", "light", "key", "n", "w", "door", "all", "lamp",
                                            "the", "drop", "can", "\x01\xff", "up", "e", "s", "read", "pool", "match"};
        noise += words[static_cast<unsigned>(i * 7919 + i / 13) % 20];
        noise += i % 4 ? " " : "\n";
    }
    CHECK(execute(lighthouse_main, {}, noise + std::string(5000, 'x'), &out) == 0 &&
          out.find("nothing to restore") != std::string::npos);
}

int main(int argc, char** argv)
{
    char scratch[200];
    const char* tmp = getenv("TMPDIR");
    std::string only = argc > 1 ? argv[1] : "";
    snprintf(scratch, sizeof(scratch), "%s/pkg-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(scratch)) return 1;
    root = std::string(scratch) + "/root";
    work = std::string(scratch) + "/work";
    base::makeDirs(root);
    base::makeDirs(work);
    setenv("MINIOS_ROOT", root.c_str(), 1);
    setenv("HOME", root.c_str(), 1);
    base::CommandResult r = base::runCommand({"python3", "tests/host/pkg/fixtures.py", root, work});
    if (r.status) return printf("fixtures.py failed:\n%s\n", r.output.c_str()), 1;
    struct { const char* name; void (*run)(); } tests[] = {
        {"versions", testVersions}, {"files", testFiles}, {"trust", testTrust},
        {"repositories", testRepositories}, {"http", testHttp}, {"crashes", testCrashes},
        {"command", testCommand}, {"samples", testSamples}};
    for (const auto& t : tests)
        if (only.empty() || only == t.name) t.run();
    removeTree(scratch);
    printf(failures ? "%d checks failed\n" : "pkg: all tests passed\n", failures);
    return failures != 0;
}
