// Starting programs and opening documents.
#include <base/apps.h>
#include <base/files.h>
#include <base/json.h>
#include <base/strings.h>
#include <base/system.h>

#include <fcntl.h>
#include <limits.h>
#include <luma/protocol.h>
#include <luma/session.h>
#include <minios.h>
#include <minios/socket.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstdio>
#include <cstring>

#include "internal.h"

namespace base {
namespace {

using detail::Fd;

constexpr off_t kLogLimit = 1 << 20;

LaunchResult failure(const std::string& text)
{
    LaunchResult r;
    r.error = text;
    return r;
}

// "https:" but not "/a:b" or "C:\x".
std::string urlScheme(const std::string& text)
{
    size_t colon = text.find(':');
    if (colon == std::string::npos || colon < 2) return "";
    for (size_t i = 0; i < colon; i++) {
        char c = text[i];
        bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!letter && (i == 0 || !((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'))) return "";
    }
    return lower(std::string_view(text).substr(0, colon));
}

// The program that gets the names has another working directory.
std::vector<std::string> absolutePaths(const std::vector<std::string>& files)
{
    std::vector<std::string> out;
    char cwd[PATH_MAX];
    for (const std::string& file : files) {
        bool plain = file.empty() || file[0] == '/' || startsWith(file, "--") || !urlScheme(file).empty();
        out.push_back(plain || !getcwd(cwd, sizeof(cwd)) ? file : pathJoin(cwd, file));
    }
    return out;
}

// Reads messages until one of type `type` arrives.
bool waitMessage(int fd, uint32_t type, std::string* message, uint64_t deadline)
{
    for (;;) {
        uint64_t now = nowMs();
        if (now >= deadline || detail::waitReadable(fd, static_cast<int>(deadline - now)) <= 0 ||
            !detail::receivePacket(fd, message, LUMA_MAX_MESSAGE) || message->size() < sizeof(luma_header))
            return false;
        luma_header h;
        std::memcpy(&h, message->data(), sizeof(h));
        if (h.type == type) return true;
        if (h.type == LUMA_ERROR) return false;
    }
}

template <size_t N> void copyText(char (&to)[N], const std::string& from)
{
    std::memcpy(to, from.data(), std::min(from.size(), N - 1));     // the rest is zero
}

// The shell starts programs for everybody.  false = there is no shell.
bool launchThroughShell(const std::string& id, const std::vector<std::string>& files, LaunchResult* result)
{
    std::string path = rootPath(format(LUMA_SHELL_SOCKET_FORMAT, static_cast<unsigned>(getuid())));
    Fd fd(detail::connectUnix(path, SOCK_SEQPACKET));
    struct ucred peer = {};
    socklen_t size = sizeof(peer);
    // The shell itself must not wait for its own answer.
    if (!fd.valid() || getsockopt(fd.get(), SOL_SOCKET, SO_PEERCRED, &peer, &size) < 0 || peer.pid == getpid())
        return false;
    if (peer.uid != getuid() && peer.uid != 0) return false;
    Json request = Json::object(), list = Json::array(), answer;
    for (const std::string& file : files) list.push(file);
    request.set("type", "launch");
    request.set("app", id);
    request.set("files", list);
    std::string text = request.dump();
    if (send(fd.get(), text.data(), text.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(text.size())) {
        *result = failure(errorText(errno));
        return true;
    }
    if (detail::waitReadable(fd.get(), 15000) <= 0 || !detail::receivePacket(fd.get(), &text, 65536) ||
        !Json::parse(text, &answer)) {
        *result = failure(tr("The desktop did not answer."));
        return true;
    }
    result->ok = answer["ok"].asBool();
    result->pid = static_cast<pid_t>(answer["pid"].asInt());
    result->error = result->ok ? "" : answer["error"].asString(tr("The program could not be started."));
    return true;
}

void* reapChild(void* argument)
{
    pid_t pid = static_cast<pid_t>(reinterpret_cast<intptr_t>(argument));
    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
    return nullptr;
}

int openLog(const std::string& id)
{
    std::string directory = homeDir() + "/Library/Logs", path = directory + "/" + id + ".log";
    struct stat st;
    makeDirs(directory);
    if (lstat(path.c_str(), &st) == 0 && st.st_size > kLogLimit) rename(path.c_str(), (path + ".old").c_str());
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
    return fd >= 0 ? fd : open("/dev/null", O_WRONLY | O_CLOEXEC);
}

}  // namespace

bool openInRunningApp(const std::string& id, const std::vector<std::string>& given)
{
    const char* display = std::getenv("LUMA_DISPLAY");
    Fd fd(detail::connectUnix(display && *display ? display : rootPath(LUMA_SOCKET), SOCK_SEQPACKET));
    if (!fd.valid() || id.size() >= sizeof(luma_app_open::app_id)) return false;
    uint64_t deadline = nowMs() + 3000;
    std::string message;
    luma_hello hello = {};
    hello.h.type = LUMA_HELLO;
    hello.version = LUMA_PROTOCOL_VERSION;
    copyText(hello.app_id, program_invocation_short_name);
    copyText(hello.app_name, program_invocation_short_name);
    if (send(fd.get(), &hello, sizeof(hello), MSG_NOSIGNAL) < 0 ||
        !waitMessage(fd.get(), LUMA_WELCOME, &message, deadline))
        return false;

    std::vector<std::string> files = absolutePaths(given);
    size_t next = 0;
    do {
        // As many as fit into one message; an empty list only activates.
        std::string payload;
        constexpr size_t room = LUMA_MAX_MESSAGE - sizeof(luma_app_open);
        for (; next < files.size() && payload.size() + files[next].size() + 1 <= room; next++)
            payload.append(files[next]).push_back('\0');
        if (payload.empty() && next < files.size()) return false;
        luma_app_open open = {};
        open.h.type = LUMA_APP_OPEN;
        copyText(open.app_id, id);
        open.length = static_cast<uint32_t>(payload.size());
        message.assign(reinterpret_cast<const char*>(&open), offsetof(luma_app_open, payload));
        message += payload;
        if (send(fd.get(), message.data(), message.size(), MSG_NOSIGNAL) < 0 ||
            !waitMessage(fd.get(), LUMA_OPEN_RESULT, &message, deadline) || message.size() < sizeof(luma_value))
            return false;
        luma_value result;
        std::memcpy(&result, message.data(), sizeof(result));
        if (result.value != 1) return false;
    } while (next < files.size());
    return true;
}

LaunchResult startApp(const AppInfo& app, const std::vector<std::string>& given,
                      const std::vector<std::string>& additions)
{
    std::vector<std::string> files = absolutePaths(given);
    AppInfo program = app;
    if (app.terminal && app.id != "terminal") {
        if (!findApp("terminal", &program)) return failure(tr("The Terminal is not installed."));
        files.insert(files.begin(), {"--run", app.executable});
    }
    if (access(program.executable.c_str(), X_OK) < 0)
        return failure(format(tr("“%s” could not be started. %s."), app.name.c_str(), errorText(errno).c_str()));

    std::vector<std::string> environment;
    auto isCapture = [](const std::string& c) { return c == "capture"; };
    bool capture = program.system && std::any_of(program.capabilities.begin(), program.capabilities.end(), isCapture);
    const char* token = std::getenv("LUMA_CAPTURE_TOKEN");
    for (char** e = environ; e && *e; e++) {
        std::string_view entry = *e, name = entry.substr(0, entry.find('='));
        // The shell's rights are its own.
        bool replaced = name == "LUMA_TOKEN" || name == "LUMA_CAPTURE_TOKEN";
        for (const std::string& a : additions) replaced = replaced || startsWith(a, std::string(name) + "=");
        if (!replaced) environment.emplace_back(entry);
    }
    if (capture && token) environment.push_back(std::string("LUMA_TOKEN=") + token);
    environment.insert(environment.end(), additions.begin(), additions.end());

    std::vector<char*> argv, envp;
    argv.push_back(const_cast<char*>(program.executable.c_str()));
    for (const std::string& f : files) argv.push_back(const_cast<char*>(f.c_str()));
    for (const std::string& e : environment) envp.push_back(const_cast<char*>(e.c_str()));
    argv.push_back(nullptr);
    envp.push_back(nullptr);

    Fd input(open("/dev/null", O_RDONLY | O_CLOEXEC)), log(openLog(app.id));
    if (!input.valid() || !log.valid()) return failure(errorText(errno));
    struct spawn_fdmap map[3] = {{input.get(), 0}, {log.get(), 1}, {log.get(), 2}};
    std::string home = homeDir();
    struct spawn_args spawn = {};
    spawn.path = program.executable.c_str();
    spawn.argv = argv.data();
    spawn.envp = envp.data();
    spawn.cwd = isDirectory(home) ? home.c_str() : "/";
    spawn.fdmap = map;
    spawn.nfdmap = 3;
    spawn.flags = SPAWN_SETSID | SPAWN_DEFSIGNALS;
    LaunchResult result;
    result.pid = minios_spawn(&spawn);
    result.ok = result.pid > 0;
    if (!result.ok) {
        result.pid = 0;
        result.error = format(tr("“%s” could not be started. %s."), app.name.c_str(), errorText(errno).c_str());
    }
    return result;
}

LaunchResult launchApp(const std::string& id, const std::vector<std::string>& given)
{
    AppInfo app;
    if (!findApp(id, &app)) return failure(format(tr("The application “%s” is not installed."), id.c_str()));
    std::vector<std::string> files = absolutePaths(given);
    LaunchResult result;
    if (app.singleInstance && !app.terminal && openInRunningApp(id, files)) {
        result.ok = true;
        return result;
    }
    if (launchThroughShell(id, files, &result)) return result;
    result = startApp(app, files);
    if (result.ok) {
        // Nobody else will wait for it, and the caller may live for days.
        pthread_t thread;
        void* pid = reinterpret_cast<void*>(static_cast<intptr_t>(result.pid));
        if (!pthread_create(&thread, nullptr, reapChild, pid)) pthread_detach(thread);
    }
    return result;
}

LaunchResult openPath(const std::string& given)
{
    std::string scheme = urlScheme(given), path = given;
    if (scheme == "file") {
        path = percentDecode(startsWith(given, "file://")
            ? std::string_view(given).substr(7) : std::string_view(given).substr(5));
        if (!startsWith(path, "/")) return failure(tr("The address is not valid."));
    } else if (!scheme.empty() && !exists(given)) {
        std::vector<AppInfo> apps = appsForType("x-scheme-handler/" + scheme);
        if (!apps.empty()) return launchApp(apps[0].id, {given});
        AppInfo browser;
        if ((scheme == "http" || scheme == "https") && findApp("browser", &browser)) return launchApp("browser", {given});
        return failure(format(tr("No application can open “%s” addresses."), scheme.c_str()));
    }

    path = absolutePaths({path})[0];
    std::string name = pathName(path);
    struct stat st;
    if (stat(path.c_str(), &st) < 0)
        return failure(format(tr("“%s” could not be opened. %s."), name.c_str(), errorText(errno).c_str()));
    FileType type = fileType(path);
    if (type.kind == "app") {
        AppInfo app, installed;
        std::string error;
        if (!loadApp(path, &app, &error))
            return failure(format(tr("“%s” is damaged: %s."), name.c_str(), error.c_str()));
        if (findApp(app.id, &installed) && pathNormalize(installed.bundle) == pathNormalize(path)) return launchApp(app.id);
        return failure(format(tr("Move “%s” to the Applications folder to use it."), app.name.c_str()));
    }
    if (type.kind == "executable" && access(path.c_str(), X_OK) == 0) return launchApp("terminal", {"--run", path});
    std::vector<AppInfo> apps = appsForFile(path);
    if (apps.empty())
        return failure(format(tr("No application can open “%s” (%s)."), name.c_str(), type.description.c_str()));
    LaunchResult result = launchApp(apps[0].id, {path});
    if (result.ok && !S_ISDIR(st.st_mode)) addRecent(path);
    return result;
}

}  // namespace base
