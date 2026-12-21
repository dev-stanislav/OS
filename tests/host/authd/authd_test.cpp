#include "../base/test.h"

#include <authd/authd.h>
#include <base/files.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <crypt.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sanitizer/common_interface_defs.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace authd;
using base::contains;

// The log goes to a file, which is searched for secrets at the end.
static std::string logFile;

// Everything the kernel would do is written down instead.
struct FakePlatform : Platform {
    uint64_t clock = 1000000;
    int64_t time = 0;
    std::string hostname, initAnswer = "ok", busy;
    std::vector<std::string> calls;
    std::vector<struct si_proc> procs;
    std::vector<struct si_netif> nets;
    std::vector<struct si_blockdev> disks;
    std::vector<struct si_mount> mounted;
    std::string output;
    int status = 0;
    const char* format = "fat";
    std::function<void()> during;

    uint64_t now() override { return clock; }
    bool setTime(int64_t t) override { return time = t, true; }
    bool setHostname(const std::string& name) override { return hostname = name, true; }
    bool timezoneExists(const std::string& name) override { return name == "Europe/Kyiv" || name == "UTC"; }
    std::string init(const std::string& request) override { return calls.push_back("init " + request), initAnswer; }
    bool mount(const std::string& device, const std::string& target, const char* type, uint32_t flags,
               const std::string& options) override
    {
        if (std::strcmp(type, format)) return errno = EINVAL, false;
        calls.push_back(base::format("mount %s %s %s %x %s", device.c_str(), target.c_str() + testRoot.size(), type, flags, options.c_str()));
        addMount(device.c_str(), target.c_str() + testRoot.size());
        return true;
    }
    bool unmount(const std::string& target) override
    {
        std::string path = target.substr(testRoot.size());
        if (path == busy) return errno = EBUSY, false;
        calls.push_back("unmount " + path);
        mounted.erase(std::remove_if(mounted.begin(), mounted.end(), [&](const si_mount& m) { return path == m.target; }), mounted.end());
        return true;
    }
    std::vector<struct si_proc> processes() override { return procs; }
    std::vector<struct si_netif> interfaces() override { return nets; }
    std::vector<struct si_blockdev> devices() override { return disks; }
    std::vector<struct si_mount> mounts() override { return mounted; }
    base::CommandResult run(const std::vector<std::string>& argv, const base::CommandOptions& options) override
    {
        std::string command = argv[0].substr(testRoot.size());
        for (size_t i = 1; i < argv.size(); i++) command += " " + argv[i];
        calls.push_back(command);
        if (during) during();
        // In small pieces, as a pipe may deliver them.
        for (size_t i = 0; options.onOutput && i < output.size(); i += 7) options.onOutput(output.substr(i, 7));
        base::CommandResult result;
        result.status = status;
        result.output = output.substr(0, options.outputLimit);
        return result;
    }

    template <size_t N> static void copy(char (&to)[N], const char* from) { snprintf(to, N, "%s", from); }
    void addMount(const char* source, const char* target)
    {
        struct si_mount m = {};
        copy(m.source, source);
        copy(m.target, target);
        mounted.push_back(m);
    }
    void addDisk(const char* name, const char* parent, uint32_t flags)
    {
        struct si_blockdev d = {};
        copy(d.name, name);
        copy(d.parent, parent);
        d.flags = flags;
        d.size = 1000000;
        disks.push_back(d);
    }
    void addProcess(const char* name, uid_t uid)
    {
        struct si_proc p = {};
        copy(p.name, name);
        p.uid = uid;
        p.state = 'S';
        procs.push_back(p);
    }
    std::string last() { return calls.empty() ? "" : calls.back(); }
};

static const char secret[] = "Пароль-ann", otherSecret[] = "Geheim-bob";

static std::string config(const char* name) { return testRoot + "/System/Config/" + name; }
static std::string hash(const char* password)
{
    char setting[CRYPT_OUTPUT_SIZE], out[CRYPT_OUTPUT_SIZE];
    return crypt_r(password, crypt_gensalt(nullptr, 0, setting), out);
}

struct Fixture {
    FakePlatform kernel;
    Authority authority{&kernel};
    Caller ann, bob, root;
    std::vector<Json> progress;

    Fixture()
    {
        if (logFile.empty()) {
            logFile = testRoot + "/authd.log";
            __sanitizer_set_report_fd(reinterpret_cast<void*>(static_cast<intptr_t>(dup(2))));
            int fd = open(logFile.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
            dup2(fd, 2);
            close(fd);
        }
        base::FileOperation op;
        for (const char* path : {"/Users", "/System/Config", "/Library", "/Volumes"})
            if (base::exists(testRoot + path)) op.remove({testRoot + path});
        put(config("passwd"), "# people\nroot:x:0:0:System:/Users/root:/System/Commands/sh\n"
                              "ann:x:1000:100:Ann Example:/Users/ann:/System/Commands/sh\n"
                              "bob:x:1001:100:Bob:/Users/bob:/System/Commands/sh\nbroken line\n");
        put(config("group"), "wheel:x:0:ann\nusers:x:100:\naudio:x:20:ann,bob\n");
        put(config("shadow"), "root:!:20000:0:99999:7:::\nann:" + hash(secret) + ":20000:0:99999:7:::\nbob:" +
                              hash(otherSecret) + ":20000:0:99999:7:::\n", 0600);
        put(config("skel/.profile"), "PS1=x\n");
        put(config("skel/Documents/Welcome.txt"), "hello\n");
        base::makeDirs(testRoot + "/Users/ann");
        base::makeDirs(testRoot + "/Volumes");
        ann.uid = 1000, ann.gid = 100, ann.name = "ann", ann.pid = 7;
        bob.uid = 1001, bob.gid = 100, bob.name = "bob", bob.pid = 8;
        root.name = "root";
        kernel.addDisk("hda", "", 0);
        kernel.addDisk("hda1", "hda", 2);
        kernel.addDisk("hda2", "hda", 2);
        kernel.addDisk("sda", "", 4);
        kernel.addDisk("sda1", "sda", 2);
        kernel.addDisk("vdb", "", 0);
        kernel.addDisk("cd0", "", 5);
        kernel.addMount("/dev/hda1", "/");
    }
    Json send(Caller& who, std::string text)
    {
        return authority.handle(who, &text, [this](const Json& p) { progress.push_back(p); });
    }
    std::string code(Caller& who, const std::string& text)
    {
        Json answer = send(who, text);
        return answer["ok"].asBool() ? "ok" : answer["code"].asString();
    }
    std::string error(Caller& who, const std::string& text) { return send(who, text)["error"].asString(); }
    void authorize() { EQ(code(ann, std::string(R"({"op":"authorize","password":")") + secret + "\"}"), "ok"); }
};

// chown() to other people is only possible for root.
static bool canChown(const char* test)
{
    if (geteuid() == 0) return true;
    std::printf("skipped: %s needs root\n", test);
    return false;
}

TEST(crypt_double)
{
    // Made with hashlib.pbkdf2_hmac().
    EQ(crypt_verify("пароль", "$pbkdf2-sha256$20$c2FsdHNhbHRzYWx0c2FsdA$qpYZUklgpOcIpLufDkaBxkKIlnl3jyLhbBaeML7eyMI"), 1);
    EQ(crypt_verify("пароль ", "$pbkdf2-sha256$20$c2FsdHNhbHRzYWx0c2FsdA$qpYZUklgpOcIpLufDkaBxkKIlnl3jyLhbBaeML7eyMI"), 0);
    EQ(crypt_verify("x", "!"), 0);
}

TEST(auth_messages)
{
    Fixture f;
    for (const char* text : {"", "{", "[]", "null", "{}", "\"op\"", R"({"op":1})", R"({"op":"nonsense"})", R"({"op":"verify"})",
                             R"({"op":"verify","user":"ann"})", R"({"op":"verify","user":"ann","password":1})",
                             R"({"op":"verify","user":"ann","password":"a\u0000b"})",
                             R"({"op":"verify","user":"a\nb","password":"x"})",
                             R"({"op":"verify","user":"ann","password":"x","extra":1})",
                             R"({"op":"power","action":"explode"})", R"({"op":"power","action":true})"})
        EQ(f.code(f.root, text), "failed");
    for (const char* text : {R"({"op":"time_set","unix":-5})", R"({"op":"time_set","unix":1.5e9,"unix":1.6e9})",
                             R"({"op":"time_set","unix":1700000000.5})", R"({"op":"time_set","unix":1e300})",
                             R"({"op":"time_set","unix":99})"})
        EQ(f.code(f.root, text), "failed");
    EQ(f.code(f.root, "{\"op\":\"status\"" + std::string(kMaxMessage, ' ') + "}"), "failed");
    EQ(f.kernel.time, int64_t{0});
    CHECK(f.kernel.calls.empty());
    std::string text = R"({"op":"verify","user":"ann","password":"typed secret"})";
    f.authority.handle(f.root, &text, {});
    CHECK(!contains(text, "secret"));
}

TEST(auth_authorize)
{
    Fixture f;
    const std::string set = R"({"op":"time_set","unix":1700000000})";
    EQ(f.code(f.ann, set), "auth_required");
    EQ(f.code(f.root, set), "ok");
    EQ(f.kernel.time, int64_t{1700000000});
    EQ(f.code(f.ann, R"({"op":"authorize","password":"wrong"})"), "denied");
    EQ(f.code(f.ann, set), "auth_required");
    f.authorize();
    EQ(f.code(f.ann, set), "ok");
    Json status = f.send(f.ann, R"({"op":"status"})");
    CHECK(status["authorized"].asBool() && status["admin"].asBool());
    EQ(status["seconds"].asInt(), int64_t{300});
    // It belongs to this connection only.
    Caller second = f.ann;
    second.authorizedUntil = 0;
    EQ(f.code(second, set), "auth_required");
    f.kernel.clock += kAuthorizedMs - 1;
    EQ(f.code(f.ann, set), "ok");
    f.kernel.clock += 1;
    EQ(f.code(f.ann, set), "auth_required");
    f.authorize();
    EQ(f.code(f.ann, R"({"op":"deauthorize"})"), "ok");
    EQ(f.code(f.ann, set), "auth_required");
    // Bob is no administrator, but may ask Ann to type her password.
    EQ(f.code(f.bob, std::string(R"({"op":"authorize","password":")") + otherSecret + "\"}"), "denied");
    EQ(f.code(f.bob, std::string(R"({"op":"authorize","user":"ann","password":")") + secret + "\"}"), "ok");
    EQ(f.code(f.bob, set), "ok");
    put(config("group"), "wheel:x:0:\n");               // the right is withdrawn
    EQ(f.code(f.bob, set), "auth_required");
}

TEST(auth_verify_and_delay)
{
    Fixture f;
    auto verify = [&](Caller& who, const std::string& user, const std::string& password) {
        Json m = Json::object({{"op", "verify"}, {"user", user}, {"password", password}});
        return f.code(who, m.dump());
    };
    EQ(verify(f.ann, "ann", secret), "ok");
    EQ(verify(f.ann, "bob", otherSecret), "denied");        // only the login window may
    EQ(verify(f.root, "bob", otherSecret), "ok");
    EQ(verify(f.root, "root", ""), "denied");               // "!" never matches
    EQ(verify(f.root, "nobody-here", "x"), "denied");
    for (int i = 0; i < 3; i++) EQ(verify(f.ann, "ann", "wrong"), "denied");
    EQ(verify(f.ann, "ann", secret), "throttled");
    EQ(verify(f.root, "ann", secret), "ok");                // other callers are not affected
    int64_t wait = f.send(f.ann, R"({"op":"verify","user":"ann","password":"x"})")["retry_after"].asInt();
    EQ(wait, int64_t{1});
    int64_t previous = 1;
    for (int i = 0; i < 9; i++) {
        f.kernel.clock += static_cast<uint64_t>(previous) * 1000;
        EQ(verify(f.ann, "ann", "wrong"), "denied");
        wait = f.send(f.ann, R"({"op":"verify","user":"ann","password":"x"})")["retry_after"].asInt();
        EQ(wait, std::min<int64_t>(60, previous * 2));
        previous = wait;
    }
    f.kernel.clock += 59000;
    EQ(verify(f.ann, "ann", secret), "throttled");
    f.kernel.clock += 1000;
    EQ(verify(f.ann, "ann", secret), "ok");
    EQ(verify(f.ann, "ann", "wrong"), "denied");            // starts from the beginning
    EQ(verify(f.ann, "ann", secret), "ok");
    // Trying many names does not help.
    for (int i = 0; i < 3; i++) EQ(verify(f.root, "nobody" + std::to_string(i), "x"), i < 2 ? "denied" : "throttled");
}

TEST(auth_simultaneous_attempts)
{
    Fixture f;
    static Fixture* fixture;
    static std::atomic<int> denied;
    fixture = &f;
    denied = 0;
    pthread_t threads[12];
    for (pthread_t& t : threads)
        pthread_create(&t, nullptr, [](void*) -> void* {
            Caller caller = fixture->ann;
            std::string text = R"({"op":"verify","user":"ann","password":"guess"})";
            if (fixture->authority.handle(caller, &text, {})["code"].asString() == "denied") denied++;
            return nullptr;
        }, nullptr);
    for (pthread_t& t : threads) pthread_join(t, nullptr);
    EQ(denied.load(), 3);
}

TEST(accounts_add_and_remove)
{
    if (!canChown("accounts_add_and_remove")) return;
    Fixture f;
    f.authorize();
    // An old home directory keeps its number out of use.
    put(testRoot + "/Users/Old/file", "x");
    CHECK(chown((testRoot + "/Users/Old").c_str(), 1005, 100) == 0);
    Json answer = f.send(f.ann, R"({"op":"user_add","name":"eva","full_name":" Єва Приклад ","password":"Neu-eva","admin":true})");
    EQ(answer.dump(), R"({"ok":true,"uid":1006})");
    Account eva;
    CHECK(findAccount("eva", &eva));
    EQ(eva.fullName, "Єва Приклад");
    EQ(eva.home, "/Users/eva");
    EQ(eva.gid, 100u);
    CHECK(isAdministrator("eva"));
    EQ(crypt_verify("Neu-eva", eva.hash.c_str()), 1);
    EQ(slurp(config("group")), "wheel:x:0:ann,eva\nusers:x:100:\naudio:x:20:ann,bob\n");
    CHECK(contains(slurp(config("passwd")), "# people\nroot:"));
    CHECK(contains(slurp(config("passwd")), "\nbroken line\neva:x:1006:100:"));
    struct stat st;
    for (const char* path : {"", "/Documents/Welcome.txt", "/.profile", "/Desktop", "/Library/Preferences"}) {
        CHECK(stat((testRoot + "/Users/eva" + path).c_str(), &st) == 0);
        EQ(st.st_uid, 1006u);
        EQ(st.st_gid, 100u);
        if (!*path) EQ(st.st_mode & 07777, 0700u);
    }
    CHECK(stat(config("shadow").c_str(), &st) == 0 && (st.st_mode & 07777) == 0600);
    CHECK(stat(config("passwd").c_str(), &st) == 0 && (st.st_mode & 07777) == 0644);

    for (const char* name : {"eva", "Eva", "", "9a", "a:b", "a/b", "../x", "root", "shared", "a b", "wheel", "users",
                             "abcdefghijklmnopqrstuvwxyz1234567"}) {
        Json m = Json::object({{"op", "user_add"}, {"name", name}, {"full_name", "X"}, {"password", "12345"}});
        EQ(f.code(f.ann, m.dump()), "failed");
    }
    EQ(f.code(f.ann, R"({"op":"user_add","name":"old","full_name":"a:b","password":"12345"})"), "failed");
    EQ(f.code(f.ann, R"({"op":"user_add","name":"old","full_name":"O","password":"123"})"), "failed");
    EQ(f.code(f.bob, R"({"op":"user_add","name":"mallory","full_name":"M","password":"12345","admin":true})"), "auth_required");

    // Removal
    EQ(f.error(f.ann, R"({"op":"user_remove","name":"ann"})"), "You cannot remove yourself.");
    EQ(f.code(f.ann, R"({"op":"user_remove","name":"root"})"), "failed");
    EQ(f.code(f.ann, R"({"op":"user_remove","name":"nobody"})"), "failed");
    f.kernel.addProcess("sh", 1006);
    EQ(f.error(f.ann, R"({"op":"user_remove","name":"eva"})"), "This user is logged in.");
    f.kernel.procs.clear();
    CHECK(symlink((testRoot + "/Users/Old").c_str(), (testRoot + "/Users/eva/link").c_str()) == 0);
    EQ(f.code(f.ann, R"({"op":"user_remove","name":"eva","delete_home":true})"), "ok");
    CHECK(!findAccount("eva", &eva) && !base::exists(testRoot + "/Users/eva") && base::exists(testRoot + "/Users/Old/file"));
    CHECK(!contains(slurp(config("shadow")), "eva") && !contains(slurp(config("group")), "eva"));
    put(testRoot + "/Users/bob/file", "x");
    EQ(f.code(f.ann, R"({"op":"user_remove","name":"bob"})"), "ok");
    CHECK(base::exists(testRoot + "/Users/bob/file"));
    EQ(slurp(config("group")), "wheel:x:0:ann\nusers:x:100:\naudio:x:20:ann\n");
}

TEST(accounts_add_is_undone)
{
    if (!canChown("accounts_add_is_undone")) return;
    Fixture f;
    // passwd cannot be replaced: nothing of the account may remain.
    std::string group = slurp(config("group"));
    CHECK(rename(config("passwd").c_str(), config("passwd.real").c_str()) == 0);
    EQ(f.code(f.root, R"({"op":"user_add","name":"eva","full_name":"E","password":"12345","admin":true})"), "failed");
    CHECK(!base::exists(testRoot + "/Users/eva"));
    EQ(slurp(config("group")), group);
    CHECK(!contains(slurp(config("shadow")), "eva"));
}

TEST(accounts_change)
{
    Fixture f;
    auto password = [&](Caller& who, const char* name, const char* old, const char* fresh) {
        Json m = Json::object({{"op", "user_password"}, {"name", name}, {"new", fresh}});
        if (old) m.set("old", old);
        return f.code(who, m.dump());
    };
    EQ(password(f.bob, "bob", "wrong", "Neu-bob1"), "denied");
    EQ(password(f.bob, "bob", nullptr, "Neu-bob1"), "denied");
    EQ(password(f.bob, "bob", otherSecret, "abc"), "failed");
    EQ(password(f.bob, "bob", otherSecret, "Neu-bob1"), "ok");
    EQ(password(f.bob, "ann", nullptr, "Neu-bob1"), "auth_required");
    Account bob;
    CHECK(findAccount("bob", &bob) && crypt_verify("Neu-bob1", bob.hash.c_str()));
    f.authorize();
    EQ(password(f.ann, "bob", nullptr, "Neu-bob2"), "ok");
    EQ(password(f.ann, "ann", nullptr, "Neu-ann1"), "denied");      // her own needs the old one
    EQ(password(f.ann, "zoe", nullptr, "Neu-ann1"), "failed");
    CHECK(findAccount("bob", &bob) && crypt_verify("Neu-bob2", bob.hash.c_str()));

    EQ(f.code(f.bob, R"({"op":"user_full_name","name":"bob","full_name":"Боб"})"), "ok");
    EQ(f.code(f.bob, R"({"op":"user_full_name","name":"ann","full_name":"Анна"})"), "auth_required");
    EQ(f.code(f.bob, R"({"op":"user_full_name","name":"bob","full_name":"x:0:0"})"), "failed");
    CHECK(findAccount(1001, &bob));
    EQ(bob.fullName, "Боб");

    EQ(f.error(f.ann, R"({"op":"user_admin","name":"ann","admin":false})"), "The last administrator must stay one.");
    EQ(f.code(f.ann, R"({"op":"user_admin","name":"bob","admin":true})"), "ok");
    CHECK(isAdministrator("bob"));
    EQ(f.code(f.ann, R"({"op":"user_admin","name":"ann","admin":false})"), "ok");
    CHECK(!isAdministrator("ann"));
    EQ(f.code(f.ann, R"({"op":"user_admin","name":"ann","admin":true})"), "auth_required");
    EQ(f.error(f.root, R"({"op":"user_remove","name":"bob"})"), "The last administrator must stay one.");
}

// Many processes change the database, some are killed in the middle: every
// reader always sees complete files and no change is lost.
TEST(accounts_crash_and_concurrency)
{
    Fixture f;
    auto worker = [&](const char* name, int rounds) {
        pid_t pid = fork();
        if (pid) return pid;
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        for (int i = 0; i < rounds; i++)
            if (setFullName(name, base::format("%s %d", name, i)) || setPassword(name, base::format("%s-%04d", name, i))) _exit(1);
        _exit(0);
    };
    auto intact = [&] {
        Account a, b;
        std::string shadow = slurp(config("shadow")), group = slurp(config("group"));
        return findAccount("ann", &a) && findAccount("bob", &b) && a.uid == 1000 && b.uid == 1001 &&
               base::startsWith(a.hash, "$pbkdf2-sha256$") && base::startsWith(b.hash, "$pbkdf2-sha256$") &&
               shadow.back() == '\n' && base::startsWith(shadow, "root:!:") && isAdministrator("ann") && !group.empty();
    };
    srand(7);
    for (int i = 0; i < 40; i++) {
        pid_t pid = worker("ann", 1000000);
        usleep(static_cast<useconds_t>(rand() % 12000));
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        if (!intact()) fail(__FILE__, __LINE__, "damaged after a crash");
    }
    pid_t one = worker("ann", 60), two = worker("bob", 60);
    int status = -1, ended = 0, bad = 0;
    while (ended < 2) {
        if (!intact()) bad++;
        pid_t pid = waitpid(-1, &status, WNOHANG);
        if (pid != one && pid != two) continue;
        ended++;
        EQ(status, 0);
    }
    EQ(bad, 0);
    Account a, b;
    CHECK(findAccount("ann", &a) && findAccount("bob", &b));
    EQ(a.fullName + ", " + b.fullName, "ann 59, bob 59");
    CHECK(crypt_verify("ann-0059", a.hash.c_str()) && crypt_verify("bob-0059", b.hash.c_str()));
}

TEST(settings_names_and_power)
{
    Fixture f;
    EQ(f.code(f.bob, R"({"op":"power","action":"restart"})"), "ok");
    EQ(f.kernel.last(), "init reboot");
    EQ(f.code(f.bob, R"({"op":"power","action":"off"})"), "ok");
    EQ(f.kernel.last(), "init poweroff");
    f.kernel.initAnswer = "";
    EQ(f.code(f.bob, R"({"op":"power","action":"off"})"), "failed");
    f.kernel.initAnswer = "ok";
    EQ(f.code(f.root, R"({"op":"service","name":"networkd","action":"restart"})"), "ok");
    EQ(f.kernel.last(), "init restart networkd");
    size_t calls = f.kernel.calls.size();
    for (const char* name : {"", "a b", "../x", "abcdefghijklmnopqrstuvwxyz1234567"})
        EQ(f.code(f.root, Json::object({{"op", "service"}, {"name", name}, {"action", "stop"}}).dump()), "failed");
    EQ(f.code(f.root, R"({"op":"service","name":"networkd","action":"reload"})"), "failed");
    EQ(f.kernel.calls.size(), calls);
    f.kernel.initAnswer = "error no such service";
    EQ(f.send(f.root, R"({"op":"service","name":"x","action":"stop"})")["detail"].asString(), "error no such service");

    base::makeDirs(testRoot + "/Library/Preferences");
    EQ(f.code(f.root, R"({"op":"timezone_set","zone":"Europe/Kyiv"})"), "ok");
    EQ(slurp(testRoot + "/Library/Preferences/timezone"), "Europe/Kyiv\n");
    EQ(f.code(f.root, R"({"op":"timezone_set","zone":"../../etc/passwd"})"), "failed");
    EQ(f.code(f.root, R"({"op":"hostname_set","name":"Mein-PC2"})"), "ok");
    EQ(slurp(config("hostname")), "Mein-PC2\n");
    EQ(f.kernel.hostname, "Mein-PC2");
    for (const char* name : {"", "-a", "a-", "a.b", "a b", "ї"})
        EQ(f.code(f.root, Json::object({{"op", "hostname_set"}, {"name", name}}).dump()), "failed");

    EQ(f.code(f.root, R"({"op":"prefs_set","domain":"locale","key":"language","value":"uk"})"), "ok");
    CHECK(contains(slurp(testRoot + "/Library/Preferences/locale.conf"), "language = uk"));
    EQ(f.code(f.root, R"({"op":"prefs_set","domain":"locale","key":"language"})"), "ok");
    CHECK(!contains(slurp(testRoot + "/Library/Preferences/locale.conf"), "uk"));
    EQ(f.code(f.root, R"({"op":"prefs_set","domain":"network","key":"a","value":"b"})"), "failed");
    EQ(f.code(f.root, R"({"op":"prefs_set","domain":"../locale","key":"a","value":"b"})"), "failed");
    EQ(f.code(f.root, R"({"op":"prefs_set","domain":"locale","key":"a = b","value":"b"})"), "failed");
}

TEST(settings_network)
{
    Fixture f;
    struct si_netif net = {};
    FakePlatform::copy(net.name, "eth0");
    f.kernel.nets.push_back(net);
    auto set = [&](const std::string& fields) {
        return f.send(f.root, R"({"op":"network_set","interface":"eth0",)" + fields + "}");
    };
    Json answer = set(R"("mode":"static","address":"10.0.2.15","netmask":"255.255.255.0","gateway":"10.0.2.2","dns":"9.9.9.9")");
    EQ(answer.dump(), R"({"ok":true,"applied":false})");
    f.kernel.addProcess("networkd", 0);
    base::Prefs prefs("network", testRoot);
    EQ(prefs.get("eth0.mode"), "static");
    EQ(prefs.get("eth0.address"), "10.0.2.15/24");
    EQ(prefs.get("eth0.gateway"), "10.0.2.2");
    CHECK(set(R"("mode":"dhcp","mtu":1400)")["applied"].asBool());
    base::Prefs again("network", testRoot);
    EQ(again.get("eth0.mode") + again.get("eth0.address") + again.get("eth0.gateway") + again.get("eth0.dns") + again.get("eth0.mtu"), "dhcp1400");
    std::string before = slurp(testRoot + "/Library/Preferences/network.conf");
    for (const char* bad : {R"("mode":"static")", R"("mode":"magic")", R"("mode":"dhcp","address":"1.2.3.4")", R"("mode":"dhcp","mtu":100)",
                            R"("mode":"dhcp","dns":"1.2.3")", R"("mode":"dhcp","dns":"1.2.3.256")", R"("mode":"dhcp","dns":"01.2.3.4")",
                            R"("mode":"static","address":"10.0.0.1","netmask":"255.0.255.0")",
                            R"("mode":"static","address":"10.0.0.1","netmask":"0.0.0.0")",
                            R"("mode":"static","address":"10.0.0.0","netmask":"255.255.255.0")",
                            R"("mode":"static","address":"10.0.0.255","netmask":"255.255.255.0")",
                            R"("mode":"static","address":"224.0.0.5","netmask":"255.255.255.0")",
                            R"("mode":"static","address":"10.0.0.1","netmask":"255.255.255.0","gateway":"10.0.1.1")",
                            R"("mode":"static","address":"10.0.0.1","netmask":"255.255.255.0","gateway":"10.0.0.1")"})
        CHECK(!set(bad)["ok"].asBool());
    EQ(f.code(f.root, R"({"op":"network_set","interface":"eth1","mode":"dhcp"})"), "failed");
    EQ(slurp(testRoot + "/Library/Preferences/network.conf"), before);
}

TEST(volumes_mount)
{
    Fixture f;
    Json answer = f.send(f.bob, R"({"op":"mount","device":"/dev/sda1","name":"Stick"})");
    EQ(answer.dump(), R"({"ok":true,"path":"/Volumes/Stick","type":"fat"})");
    EQ(f.kernel.last(), base::format("mount sda1 /Volumes/Stick fat %x uid=1001,gid=100,umask=022", MS_NOSUID | MS_NODEV));
    EQ(f.error(f.bob, R"({"op":"mount","device":"sda1"})"), "The volume is mounted already.");
    EQ(f.code(f.bob, R"({"op":"mount","device":"vdb"})"), "auth_required");
    EQ(f.code(f.bob, R"({"op":"unmount","device":"hda1"})"), "auth_required");
    EQ(f.code(f.root, R"({"op":"unmount","device":"hda1"})"), "denied");
    f.kernel.busy = "/Volumes/Stick";
    EQ(f.error(f.bob, R"({"op":"unmount","device":"sda1"})"), "Files on this volume are in use.");
    f.kernel.busy = "";
    EQ(f.code(f.bob, R"({"op":"unmount","device":"sda1"})"), "ok");
    CHECK(!base::exists(testRoot + "/Volumes/Stick"));
    EQ(f.error(f.bob, R"({"op":"unmount","device":"sda1"})"), "The volume is not mounted.");
    for (const char* name : {"../x", "/x", ".x", "-x", "", "a,b", " a"})
        EQ(f.code(f.root, Json::object({{"op", "mount"}, {"device", "sda1"}, {"name", name}}).dump()), "failed");
    f.kernel.format = "none";
    EQ(f.error(f.bob, R"({"op":"mount","device":"sda1"})"), "The volume could not be opened.");
    CHECK(!base::exists(testRoot + "/Volumes/sda1"));
    f.kernel.format = "mnfs";
    EQ(f.code(f.bob, R"({"op":"mount","device":"cd0"})"), "ok");
    CHECK(contains(f.kernel.last(), base::format(" %x ", MS_NOSUID | MS_NODEV | MS_RDONLY)));
}

TEST(volumes_format_and_check)
{
    Fixture f;
    auto format = [&](Caller& who, const char* device, const char* confirm, int64_t size, const char* type = "fat32") {
        return f.code(who, Json::object({{"op", "format"}, {"device", device}, {"type", type}, {"label", "DATA 1"},
                                         {"confirm", confirm}, {"size", size}}).dump());
    };
    EQ(format(f.ann, "sda1", "sda1", 1000000), "auth_required");
    EQ(format(f.root, "sda1", "sda", 1000000), "denied");
    EQ(format(f.root, "sda1", "sda1", 1000001), "denied");
    EQ(f.code(f.root, R"({"op":"format","device":"sda1","type":"fat32"})"), "failed");
    for (const char* device : {"hda", "hda1", "hda2"}) EQ(format(f.root, device, device, 1000000), "denied");
    EQ(format(f.root, "nothing", "nothing", 1000000), "failed");
    EQ(format(f.root, "cd0", "cd0", 1000000), "failed");
    EQ(format(f.root, "sda1", "sda1", 1000000, "ntfs"), "failed");
    f.kernel.addMount("/dev/sda1", "/Volumes/Stick");
    EQ(format(f.root, "sda1", "sda1", 1000000), "failed");
    EQ(format(f.root, "sda", "sda", 1000000), "failed");
    CHECK(f.kernel.calls.empty());
    f.kernel.mounted.pop_back();
    f.kernel.output = "writing...\n";
    EQ(format(f.root, "sda1", "sda1", 1000000), "ok");
    EQ(f.kernel.last(), "/System/Commands/mkfs -t fat32 -L DATA 1 /dev/sda1");
    CHECK(!f.progress.empty() && f.progress[0].has("output"));
    f.kernel.status = 1;
    EQ(format(f.root, "sda1", "sda1", 1000000, "mnfs"), "failed");

    f.kernel.output = "fixed 2 errors\n";
    Json answer = f.send(f.root, R"({"op":"check","device":"sda1","repair":true})");
    EQ(f.kernel.last(), "/System/Commands/fsck -y /dev/sda1");
    CHECK(answer["clean"].asBool() && answer["repaired"].asBool());
    f.kernel.status = 4;
    CHECK(!f.send(f.root, R"({"op":"check","device":"sda1"})")["clean"].asBool(true));
    EQ(f.kernel.last(), "/System/Commands/fsck -n /dev/sda1");
    EQ(f.code(f.root, R"({"op":"check","device":"hda1"})"), "failed");
    f.kernel.status = 127;
    EQ(f.code(f.root, R"({"op":"check","device":"sda1"})"), "failed");
}

TEST(packages)
{
    Fixture f;
    f.kernel.output = R"({"event":"progress","stage":"download","package":"org.x","done":1,"total":2})" "\nnoise\n"
                      R"({"event":"warning","text":"old list"})" "\n"
                      R"({"event":"result","ok":true,"changes":[{"id":"org.x"}]})" "\n";
    EQ(f.code(f.ann, R"({"op":"package_install","id":"org.x"})"), "auth_required");
    Json answer = f.send(f.root, R"({"op":"package_install","id":"org.x@1.2"})");
    EQ(answer.dump(), R"({"ok":true,"changes":[{"id":"org.x"}]})");
    EQ(f.kernel.last(), "/System/Commands/minipkg --json install org.x@1.2");
    EQ(f.progress.size(), size_t{2});
    EQ(f.progress[0]["stage"].asString(), "download");
    EQ(f.code(f.root, R"({"op":"package_remove","id":"org.x"})"), "ok");
    EQ(f.kernel.last(), "/System/Commands/minipkg --json remove org.x");
    EQ(f.code(f.root, R"({"op":"update_apply"})"), "ok");
    EQ(f.kernel.last(), "/System/Commands/minipkg --json upgrade");
    put(testRoot + "/a.mpk", "x");
    EQ(f.code(f.root, R"({"op":"package_install","allow_unsigned":true,"path":")" + testRoot + "/a.mpk\"}"), "ok");
    EQ(f.kernel.last(), "/System/Commands/minipkg --json --allow-unsigned install " + testRoot + "/a.mpk");
    size_t calls = f.kernel.calls.size();
    for (const char* bad : {R"({"op":"package_install"})", R"({"op":"package_install","id":"a","path":"/a.mpk"})",
                            R"({"op":"package_install","id":"--allow-unsigned"})", R"({"op":"package_remove","id":"-y"})",
                            R"({"op":"package_install","path":"/none.mpk"})", R"({"op":"package_install","path":"a.mpk"})",
                            R"({"op":"package_remove","id":"/a/b"})"})
        EQ(f.code(f.root, bad), "failed");
    EQ(f.kernel.calls.size(), calls);
    f.kernel.output = R"({"event":"result","ok":false,"error":"no such package"})" "\n";
    EQ(f.error(f.root, R"({"op":"package_install","id":"org.y"})"), "no such package");
    f.kernel.output = "crash";
    f.kernel.status = 139;
    EQ(f.error(f.root, R"({"op":"package_install","id":"org.y"})"), "The package manager failed.");
}

// Mutated messages of an unprivileged user: no crash, a proper answer to each, and
// nothing that needs rights happens.
TEST(handler_fuzz)
{
    Fixture f;
    const std::string seeds[] = {
        R"({"op":"verify","user":"ann","password":"x"})", R"({"op":"authorize","password":"x","user":"ann"})",
        R"({"op":"time_set","unix":1700000000})", R"({"op":"user_add","name":"eve","full_name":"E","password":"12345","admin":true})",
        R"({"op":"user_password","name":"bob","old":"x","new":"12345"})", R"({"op":"user_remove","name":"ann","delete_home":true})",
        R"({"op":"mount","device":"vdb","name":"a","type":"fat","readonly":true})", R"({"op":"unmount","device":"hda1"})",
        R"({"op":"format","device":"sda1","type":"fat32","label":"a","confirm":"sda1","size":1000000})",
        R"({"op":"network_set","interface":"eth0","mode":"static","address":"1.2.3.4","netmask":"255.0.0.0"})",
        R"({"op":"package_install","id":"a"})", R"({"op":"prefs_set","domain":"locale","key":"a","value":"b"})",
        R"({"op":"service","name":"a","action":"stop"})", R"({"op":"hostname_set","name":"a"})", R"({"op":"status"})",
    };
    const char* tokens[] = {"{", "}", "\"", "\\u0000", ",", ":", "-", "9", "\xff", "null", "true", "\"op\"", "/", "..", "\n"};
    std::string passwd = slurp(config("passwd")), group = slurp(config("group")), shadow = slurp(config("shadow"));
    srand(99);
    int understood = 0;
    for (int i = 0; i < 30000; i++) {
        std::string text = seeds[static_cast<size_t>(rand()) % std::size(seeds)];
        for (int k = rand() % 4; k > 0; k--) {
            size_t at = static_cast<size_t>(rand()) % (text.size() + 1);
            switch (rand() % 4) {
            case 0: text.insert(at, tokens[static_cast<size_t>(rand()) % std::size(tokens)]); break;
            case 1: text.erase(at, static_cast<size_t>(rand() % 8)); break;
            case 2: if (at < text.size()) text[at] = static_cast<char>(rand()); break;
            case 3: text.replace(at, std::string::npos, seeds[static_cast<size_t>(rand()) % std::size(seeds)], at % 10); break;
            }
        }
        Json answer = f.send(f.bob, text);
        CHECK(answer["ok"].type() == Json::Bool);
        if (!answer["ok"].asBool()) {
            CHECK(answer["error"].isString() && answer["code"].isString());
            if (answer["code"].asString() != "failed") understood++;
        }
    }
    CHECK(understood > 1000);
    EQ(f.kernel.time, int64_t{0});
    CHECK(f.kernel.calls.empty());
    EQ(slurp(config("group")), group);
    EQ(slurp(config("shadow")), shadow);
    EQ(slurp(config("passwd")), passwd);
}

struct Listener {
    Authority* authority;
    int stop[2];
    pthread_t thread;
    std::string path = testRoot + "/Temporary/run/auth.sock";
    explicit Listener(Authority* a) : authority(a)
    {
        unlink(path.c_str());
        if (pipe(stop) < 0) fail(__FILE__, __LINE__, "pipe");
        pthread_create(&thread, nullptr, [](void* p) -> void* {
            auto* self = static_cast<Listener*>(p);
            if (!serve(*self->authority, self->path, self->stop[0])) fail(__FILE__, __LINE__, std::strerror(errno));
            return nullptr;
        }, this);
        for (int i = 0; i < 500 && !base::AdminConnection().connected(); i++) usleep(10000);
    }
    ~Listener()
    {
        close(stop[1]);
        pthread_join(thread, nullptr);
        close(stop[0]);
        usleep(100000);         // the threads of the last connections
    }
};

TEST(socket_requests)
{
    Fixture f;
    f.kernel.output = R"({"event":"progress","stage":"install","package":"a","done":1,"total":1})" "\n"
                      R"({"event":"result","ok":true})" "\n";
    Listener listener(&f.authority);
    base::AdminConnection connection;
    CHECK(connection.connected());
    Json status = connection.request(Json::object({{"op", "status"}}));
    CHECK(status["ok"].asBool());
    EQ(status["admin"].asBool(), geteuid() == 0);
    int events = 0;
    Json answer = connection.request(Json::object({{"op", "package_install"}, {"id", "a"}}), 5000, [&](const Json& p) {
        EQ(p["event"].asString(), "progress");
        events++;
    });
    if (geteuid() == 0) EQ(events, 1);
    EQ(answer["ok"].asBool(), geteuid() == 0);
    // Too long, then the connection still works.
    Json big = Json::object({{"op", "status"}, {"x", std::string(kMaxMessage, 'x')}});
    EQ(connection.request(big)["code"].asString(), "failed");
    CHECK(connection.request(Json::object({{"op", "status"}}))["ok"].asBool());
    base::setLanguage("uk");
    put(testRoot + "/System/Library/Locales/uk/system.lang", slurp("assets/dist/Locales/uk/system.lang"));
    base::setLanguage("uk");
    EQ(connection.request(Json::object({{"op", "x"}}))["error"].asString(), "Запит невідомий.");
    base::setLanguage("en");
}

// A process of Bob: the rights come from the socket, not from what it says.
TEST(socket_other_user)
{
    if (geteuid() != 0) return void(std::printf("skipped: socket_other_user needs root\n"));
    Fixture f;
    Listener listener(&f.authority);
    int report[2];
    CHECK(pipe(report) == 0);
    pid_t pid = fork();
    if (!pid) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (chdir((testRoot + "/Temporary/run").c_str()) < 0) _exit(2);
        setenv("MINIOS_ROOT", "", 1);
        if (setgid(100) < 0 || setuid(1001) < 0) _exit(3);
        std::string text;
        auto ask = [&](int fd, const std::string& message) {
            char buffer[4096];
            if (send(fd, message.data(), message.size(), MSG_NOSIGNAL) < 0) return std::string("closed");
            ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
            Json answer;
            if (n <= 0 || !Json::parse(std::string(buffer, static_cast<size_t>(n)), &answer)) return std::string("closed");
            return answer["ok"].asBool() ? answer["user"].asString("ok") : answer["code"].asString();
        };
        int fds[12];
        for (int& fd : fds) {
            struct sockaddr_un a = {AF_UNIX, "auth.sock"};
            fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
            if (connect(fd, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) < 0) text += "E";
        }
        text += ask(fds[0], R"({"op":"status"})") + " " + ask(fds[0], R"({"op":"time_set","unix":1700000000})") + " ";
        text += ask(fds[0], std::string(R"({"op":"verify","user":"bob","password":")") + otherSecret + "\"}") + " ";
        int accepted = 0;
        for (int fd : fds) accepted += ask(fd, R"({"op":"status"})") == "bob";
        text += std::to_string(accepted);
        _exit(write(report[1], text.data(), text.size()) < 0);
    }
    close(report[1]);
    char buffer[200] = "";
    ssize_t n = read(report[0], buffer, sizeof(buffer) - 1);
    close(report[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    // Other people may not be able to enter the directory of the test.
    if (n <= 0 && WEXITSTATUS(status) == 2) return void(std::printf("skipped: cannot enter the directory\n"));
    EQ(std::string(buffer), "bob auth_required ok 8");
    EQ(f.kernel.time, int64_t{0});
}

TEST(socket_directory)
{
    Fixture f;
    std::string open = testRoot + "/open";
    CHECK(mkdir(open.c_str(), 0777) == 0 && chmod(open.c_str(), 0777) == 0);
    CHECK(!serve(f.authority, open + "/auth.sock", -1));
    EQ(errno, EPERM);
}

// The real platform against a socket that behaves like init.
TEST(platform_init)
{
    Fixture f;
    Platform* system = systemPlatform();
    std::string path = testRoot + "/Temporary/run/init.sock";
    base::makeDirs(testRoot + "/Temporary/run");
    unlink(path.c_str());
    EQ(system->init("reboot"), "");
    struct sockaddr_un a = {};
    a.sun_family = AF_UNIX;
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", path.c_str());
    int listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    CHECK(bind(listener, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) == 0 && listen(listener, 4) == 0);
    pid_t pid = fork();
    if (!pid) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        for (;;) {
            int fd = accept(listener, nullptr, nullptr);
            char text[256];
            ssize_t n = recv(fd, text, sizeof(text), 0);
            std::string request(text, n > 0 ? static_cast<size_t>(n) : 0);
            std::string answer = request == "restart networkd" ? "ok" : "error no such service";
            send(fd, answer.data(), answer.size(), MSG_NOSIGNAL);
            close(fd);
        }
    }
    close(listener);
    EQ(system->init("restart networkd"), "ok");
    EQ(system->init("restart x"), "error no such service");
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    unlink(path.c_str());
    bool self = false;
    for (const struct si_proc& p : system->processes()) self = self || p.pid == getpid();
    CHECK(self);
}

// Runs last (tests are called in the order of this file).
TEST(zz_log_has_no_secrets)
{
    Fixture f;
    f.authorize();
    std::string log = slurp(logFile);
    CHECK(contains(log, "authorize, by ann (uid 1000, pid 7): ok"));
    for (const char* word : {secret, otherSecret, "Neu-", "typed secret", "guess", "$pbkdf2"})
        if (contains(log, word)) fail(__FILE__, __LINE__, std::string("in the log: ") + word);
}
