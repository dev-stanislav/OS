#include "test.h"

#include <base/apps.h>
#include <base/files.h>
#include <base/json.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <base/system.h>

#include <luma/protocol.h>
#include <luma/session.h>

#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <poll.h>
#include <pthread.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace base;

static std::string bundle(const char* id) { return testRoot + "/Applications/" + id + ".miniapp"; }
static void addApp(const char* id, const std::string& manifest, const std::string& script = "#!/bin/sh\n")
{
    put(bundle(id) + "/app.json", manifest);
    put(bundle(id) + "/" + id, script, 0755);
}

// Serves one connection after the other in another process, so that SO_PEERCRED
// shows a foreign pid.
static pid_t serve(const std::string& path, const std::function<void(int)>& client)
{
    makeDirs(pathParent(path));
    unlink(path.c_str());
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    struct sockaddr_un a = {};
    a.sun_family = AF_UNIX;
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", path.c_str());
    if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) < 0) fail(__FILE__, __LINE__, "bind " + path);
    pid_t pid = fork();
    if (!pid) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        listen(fd, 5);              // the listener's pid is what peers see
        for (;;) {
            int c = accept(fd, nullptr, nullptr);
            if (c < 0) _exit(0);
            client(c);
            close(c);
        }
    }
    close(fd);
    usleep(50000);
    return pid;
}
static void stop(pid_t pid, const std::string& path)
{
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    unlink(path.c_str());
}
static std::string waitFor(const std::string& path, const char* text)
{
    for (int i = 0; i < 100 && !contains(slurp(path), text); i++) usleep(20000);
    return slurp(path);
}

TEST(apps_manifests)
{
    runCommand({"rm", "-rf", testRoot + "/Applications"});
    addApp("editor", R"({"id":"editor","name":"Text Editor","names":{"uk":"Редактор"},"icon":"apps/editor",
        "documents":["text/plain","ext:md"],"category":"productivity","version":"1.2"})");
    put(testRoot + "/System/Library/Icons/apps/editor.svg", "<svg/>");
    AppInfo app;
    std::string error;
    CHECK(loadApp(bundle("editor") + "/", &app, &error));
    EQ(app.name, "Text Editor");
    EQ(app.icon, testRoot + "/System/Library/Icons/apps/editor.svg");
    EQ(app.executable, bundle("editor") + "/editor");
    CHECK(app.singleInstance && !app.hidden);
    EQ(app.system, geteuid() == 0);
    chmod(app.executable.c_str(), 0777);
    CHECK(loadApp(bundle("editor"), &app) && !app.system);
    chmod(app.executable.c_str(), 0755);
    setLanguage("uk");
    CHECK(findApp("editor", &app) && app.name == "Редактор");
    setLanguage("en");

    const char* bad[] = {
        "", "[]", "{}", R"({"id":"bad"})", R"({"id":"BAD","name":"x"})", R"({"id":"other","name":"x"})",
        R"({"id":"bad","name":"a\nb"})", R"({"id":"bad","name":"x","category":"fun"})",
        R"({"id":"bad","name":"x","executable":"../../bin/sh"})", R"({"id":"bad","name":"x","executable":"/bin/sh"})",
        R"({"id":"bad","name":"x","icon":"../x.svg"})", R"({"id":"bad","name":"x","documents":"text/plain"})",
        R"({"id":"bad","name":"x","keywords":[1]})", R"({"id":"bad","name":"x","executable":"a\u0000b"})",
    };
    for (const char* text : bad) {
        put(testRoot + "/Applications/bad.miniapp/app.json", text);
        error.clear();
        if (loadApp(bundle("bad"), &app, &error) || error.empty()) fail(__FILE__, __LINE__, std::string("accepted: ") + text);
    }
    CHECK(!findApp("../../etc", &app) && !findApp("", &app) && !findApp("missing", &app));

    // A copy at home does not replace the system's application.
    put(homeDir() + "/Applications/editor.miniapp/app.json", R"({"id":"editor","name":"Fake"})");
    put(homeDir() + "/Applications/tool.miniapp/app.json", R"({"id":"tool","name":"A tool"})");
    std::vector<AppInfo> apps = installedApps();
    EQ(apps.size(), size_t{2});
    if (apps.size() == 2) CHECK(apps[0].name == "A tool" && apps[1].name == "Text Editor" && !apps[0].system);
    EQ(apps[0].icon, testRoot + "/System/Library/Icons/apps/generic-app.svg");
    runCommand({"rm", "-rf", testRoot + "/Applications/bad.miniapp", homeDir() + "/Applications"});
}

TEST(apps_file_types)
{
    std::string dir = testRoot + "/types/";
    setLanguage("en");
    auto type = [&](const std::string& name, const std::string& content, int mode = 0644) {
        put(dir + name, content, mode);
        return fileType(dir + name).mime;
    };
    EQ(type("a.TXT", ""), "text/plain");
    EQ(type("b.cpp", ""), "text/x-c++");
    EQ(type("Makefile", "all:"), "text/x-makefile");
    EQ(type("c.tar.gz", ""), "application/gzip");
    EQ(type("png", "\x89PNG\r\n\x1a\n...."), "image/png");
    EQ(type("jpg", "\xFF\xD8\xFF\xE0"), "image/jpeg");
    EQ(type("zip", std::string("PK\3\4abc")), "application/zip");
    EQ(type("wav", std::string("RIFF\1\2\3\4WAVEfmt ")), "audio/x-wav");
    EQ(type("tar", std::string(257, '\0') + "ustar  "), "application/x-tar");
    EQ(type("iso", std::string(32769, '\0') + "CD001" + std::string(10, '\0')), "application/x-iso9660-image");
    EQ(type("elf", std::string("\x7F" "ELF\1\1\1") + std::string(9, '\0') + std::string("\2\0\3\0", 4) + std::string(40, '\0'), 0755), "application/x-executable");
    EQ(type("obj", std::string("\x7F" "ELF\1\1\1") + std::string(9, '\0') + std::string("\1\0\3\0", 4)), "application/x-object");
    EQ(type("script", "#!/usr/bin/env python3\nprint()"), "text/x-python");
    EQ(type("script2", "#!/bin/sh"), "text/x-shellscript");
    EQ(type("empty", ""), "application/x-empty");
    EQ(type("utf8", "Їжак\n"), "text/plain");
    std::string cut = std::string(4095, 'a') + "ї" + std::string(500, 'b');     // split by the sample
    EQ(type("utf8long", cut), "text/plain");
    EQ(type("latin1", "caf\xE9 noir"), "application/octet-stream");
    EQ(type("binary", std::string("ab\0cd", 5)), "application/octet-stream");
    EQ(type("page", " <!DOCTYPE html><p>"), "text/html");
    EQ(type("BMW", "BMW is a car maker from Munich"), "text/plain");
    EQ(fileType(dir + "png", false).mime, "application/octet-stream");
    EQ(fileType("/no/such/x.png").mime, "image/png");
    EQ(fileType("/dev/null").mime, "inode/special");
    symlink("nowhere", (dir + "broken").c_str());
    EQ(fileType(dir + "broken").mime, "inode/symlink");
    FileType folder = fileType(dir);
    CHECK(folder.mime == "inode/directory" && folder.kind == "folder" && folder.icon == "files/folder");
    makeDirs(homeDir() + "/Downloads");
    EQ(fileType(homeDir() + "/Downloads").icon, "files/folder-downloads");
    makeDirs(testRoot + "/Volumes/STICK");
    EQ(fileType(testRoot + "/Volumes/STICK").kind, "disk");
    EQ(fileType(bundle("editor")).kind, "app");
    EQ(iconPath("symbols/search"), testRoot + "/System/Library/Icons/symbols/search.svg");
    EQ(iconPath("../../x"), testRoot + "/System/Library/Icons/files/unknown.svg");
}

TEST(apps_for_files)
{
    addApp("viewer", R"({"id":"viewer","name":"Viewer","documents":["image/*","text/markdown"]})");
    addApp("photos", R"({"id":"photos","name":"Photos","documents":["image/png"]})");
    std::string dir = testRoot + "/types/";
    auto ids = [](const std::vector<AppInfo>& apps) {
        std::string out;
        for (const AppInfo& a : apps) out += a.id + " ";
        return out;
    };
    EQ(ids(appsForFile(dir + "png")), "photos viewer ");
    EQ(ids(appsForFile(dir + "jpg")), "viewer ");
    EQ(ids(appsForFile(dir + "b.cpp")), "editor ");             // source is text
    EQ(ids(appsForFile("/x/notes.md")), "editor viewer ");
    EQ(ids(appsForFile(dir + "zip")), "");
    CHECK(setDefaultApp("image/png", "viewer"));
    EQ(ids(appsForFile(dir + "png")), "viewer photos ");
    CHECK(!setDefaultApp("image/png", "missing"));
}

TEST(apps_start_directly)
{
    addApp("probe", R"({"id":"probe","name":"Probe","capabilities":["capture"]})",
           "#!/bin/sh\necho \"args: $*\"\necho \"pwd: $(pwd)\"\necho \"token: $LUMA_TOKEN/$LUMA_CAPTURE_TOKEN\" >&2\n"
           "echo \"extra: $EXTRA\"\nps -o sid= -p $$ | grep -qw $$ && echo own session\necho end\n");
    std::string log = homeDir() + "/Library/Logs/probe.log";
    setenv("LUMA_TOKEN", "shellsecret", 1);
    setenv("LUMA_CAPTURE_TOKEN", "capturesecret", 1);
    char before[4096];
    if (!getcwd(before, sizeof(before)) || chdir(testRoot.c_str())) return;
    LaunchResult r = launchApp("probe", {"rel.txt", "/abs/x", "https://a.b/c"});
    CHECK(chdir(before) == 0);
    CHECK(r.ok && r.pid > 0);
    std::string text = waitFor(log, "end\n");
    CHECK(contains(text, "args: " + testRoot + "/rel.txt /abs/x https://a.b/c\n"));
    CHECK(contains(text, "pwd: " + homeDir()));
    CHECK(contains(text, geteuid() ? "token: /\n" : "token: capturesecret/\n"));
    CHECK(contains(text, "own session"));
    // The child is waited for.
    for (int i = 0; i < 50 && kill(r.pid, 0) == 0; i++) usleep(20000);
    CHECK(kill(r.pid, 0) < 0);

    AppInfo app;
    CHECK(findApp("probe", &app));
    app.system = false;             // a downloaded program gets no token
    put(log, std::string(2 << 20, 'l'));
    r = startApp(app, {}, {"EXTRA=42"});
    CHECK(r.ok);
    text = waitFor(log, "end\n");
    CHECK(contains(text, "token: /\n") && contains(text, "extra: 42") && text.size() < 1000);
    EQ(slurp(log + ".old").size(), size_t{2 << 20});
    waitpid(r.pid, nullptr, 0);
    unsetenv("LUMA_TOKEN");
    unsetenv("LUMA_CAPTURE_TOKEN");

    chmod(app.executable.c_str(), 0644);
    r = launchApp("probe");
    CHECK(!r.ok && !r.error.empty() && r.pid == 0);
    CHECK(!launchApp("missing").ok);
    addApp("cli", R"({"id":"cli","name":"Cli","terminal":true})");
    CHECK(contains(launchApp("cli").error, "Terminal"));
    addApp("terminal", R"({"id":"terminal","name":"Terminal"})", "#!/bin/sh\necho \"$*\"\n");
    CHECK(launchApp("cli", {"/f"}).ok);
    EQ(waitFor(homeDir() + "/Library/Logs/cli.log", "/f"), "--run " + bundle("cli") + "/cli /f\n");
}

TEST(apps_through_the_shell)
{
    std::string path = testRoot + format("/Temporary/run/shell-%u.sock", static_cast<unsigned>(getuid()));
    std::string record = testRoot + "/shell-record";
    pid_t pid = serve(path, [&](int fd) {
        char buffer[4096];
        ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
        std::string text(buffer, n > 0 ? static_cast<size_t>(n) : 0);
        Json m;
        CHECK(Json::parse(text, &m));
        writeFile(record, text);
        if (m["type"].asString() == "notify") {
            const char reply[] = "{\"type\":\"activated\",\"id\":\"n1\",\"action\":\"open\"}";
            send(fd, reply, sizeof(reply) - 1, 0);
            usleep(200000);
        } else {
            std::string reply = m["app"].asString() == "viewer" ? "{\"ok\":true,\"pid\":4242}" : "{\"ok\":false,\"error\":\"no\"}";
            send(fd, reply.data(), reply.size(), 0);
        }
    });
    LaunchResult r = launchApp("viewer", {"/a b"});
    CHECK(r.ok && r.pid == 4242);
    EQ(slurp(record), R"({"type":"launch","app":"viewer","files":["/a b"]})");
    r = launchApp("photos");
    CHECK(!r.ok && r.error == "no");

    CHECK(notificationFd() < 0);
    Notification n;
    n.id = "n1", n.title = "Готово", n.sound = true;
    n.actions = {{"open", "Open"}};
    CHECK(postNotification("editor", n));
    struct pollfd p = {notificationFd(), POLLIN, 0};
    poll(&p, 1, 2000);
    std::string id, action;
    CHECK(nextNotificationAction(&id, &action) && id == "n1" && action == "open");
    EQ(slurp(record), "{\"type\":\"notify\",\"app\":\"editor\",\"id\":\"n1\",\"title\":\"Готово\",\"body\":\"\","
                      "\"icon\":\"\",\"actions\":[{\"id\":\"open\",\"title\":\"Open\"}],\"sound\":true,\"urgent\":false}");
    CHECK(!nextNotificationAction(&id, &action));
    usleep(300000);                                     // this shell hangs up
    CHECK(postNotification("editor", n));               // connects again
    stop(pid, path);
    usleep(20000);
    postNotification("editor", n);
    CHECK(!postNotification("editor", n) && notificationFd() < 0);
}

TEST(apps_running_instance)
{
    std::string path = testRoot + "/ws.sock", record = testRoot + "/ws-record";
    pid_t pid = serve(path, [&](int fd) {
        std::vector<char> buffer(LUMA_MAX_MESSAGE);
        luma_hello hello;
        if (recv(fd, &hello, sizeof(hello), 0) != sizeof(hello) || hello.h.type != LUMA_HELLO) return;
        luma_screen screen = {};
        screen.h.type = LUMA_CLIPBOARD_CHANGED;         // something else comes first
        send(fd, &screen, sizeof(luma_header), 0);
        screen.h.type = LUMA_WELCOME;
        send(fd, &screen, sizeof(screen), 0);
        std::string all;
        for (ssize_t n; (n = recv(fd, buffer.data(), buffer.size(), 0)) > 0;) {
            auto* open = reinterpret_cast<luma_app_open*>(buffer.data());
            all += std::string(open->app_id) + ":" + format("%u;", open->length) + (open->length ? open->payload : "");
            writeFile(record, all);
            luma_value result = {};
            result.h.type = LUMA_OPEN_RESULT;
            result.value = std::string(open->app_id) == "editor";
            send(fd, &result, sizeof(result), 0);
        }
    });
    setenv("LUMA_DISPLAY", path.c_str(), 1);
    LaunchResult r = launchApp("editor", {"/a/b.txt"});
    CHECK(r.ok && r.pid == 0);
    EQ(slurp(record), "editor:9;/a/b.txt");
    CHECK(openInRunningApp("editor", {}));
    CHECK(!openInRunningApp("photos", {}));
    std::vector<std::string> many(300, "/" + std::string(999, 'x'));     // needs several messages
    CHECK(openInRunningApp("editor", many));
    CHECK(contains(slurp(record), "editor:98") || slurp(record).size() > 1000);
    CHECK(!openInRunningApp("editor", {"/" + std::string(200000, 'x')}));

    // openPath: documents, links, bundles, addresses, nonsense
    put(testRoot + "/types/doc.md", "x");
    CHECK(openPath(testRoot + "/types/doc.md").ok);
    EQ(recentFiles().at(0), testRoot + "/types/doc.md");
    CHECK(openPath("file://" + testRoot + "/types/a.TXT").ok);
    EQ(recentFiles().at(0), testRoot + "/types/a.TXT");
    CHECK(openPath(bundle("editor")).ok);
    CHECK(!openPath("/no/such/file").ok);
    CHECK(!openPath("https://example.org/").ok);
    addApp("browser", R"({"id":"browser","name":"Browser"})");
    CHECK(openPath("https://example.org/").ok);
    CHECK(!openPath("gopher://example.org/").ok);
    CHECK(contains(openPath(testRoot + "/types/zip").error, "ZIP archive"));
    unlink((testRoot + "/types/a.TXT").c_str());
    EQ(recentFiles().size(), size_t{1});
    stop(pid, path);
    setenv("LUMA_DISPLAY", (testRoot + "/none").c_str(), 1);
}

TEST(apps_admin_connection)
{
    AdminConnection none;
    CHECK(!none.connected());
    Json answer = none.request(Json::object());
    CHECK(!answer["ok"].asBool(true) && answer["code"].asString() == "failed");
    std::string path = testRoot + "/Temporary/run/auth.sock";
    pid_t pid = serve(path, [&](int fd) {
        char buffer[4096];
        for (ssize_t n; (n = recv(fd, buffer, sizeof(buffer), 0)) > 0;) {
            std::string text(buffer, static_cast<size_t>(n));
            if (contains(text, "hang")) continue;
            if (contains(text, "junk")) send(fd, "junk", 4, 0);
            send(fd, "{\"progress\":0.5}", 16, 0);
            send(fd, "{\"ok\":true,\"x\":1}", 17, 0);
        }
    });
    AdminConnection c;
    CHECK(c.connected());
    double progress = 0;
    Json request = Json::object();
    request.set("op", "x");
    answer = c.request(request, 2000, [&](const Json& p) { progress = p["progress"].asNumber(); });
    CHECK(answer["ok"].asBool() && answer["x"].asInt() == 1 && progress == 0.5);
    request.set("op", "hang");
    CHECK(!c.request(request, 100)["ok"].asBool() && !c.connected());
    AdminConnection d;
    request.set("op", "junk");
    CHECK(!d.request(request, 1000)["ok"].asBool(true));
    stop(pid, path);
}
