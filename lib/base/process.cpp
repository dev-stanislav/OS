// Child processes, logging, clocks, local sockets.
#include <base/files.h>
#include <base/strings.h>
#include <base/system.h>

#include <fcntl.h>
#include <minios.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "internal.h"

namespace base {

uint64_t nowMs()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000 + static_cast<uint64_t>(ts.tv_nsec) / 1000000;
}

// --- Logging -----------------------------------------------------------------

static void logLine(const char* kind, const char* fmt, va_list args)
{
    char line[2048];
    int n = std::snprintf(line, sizeof(line) - 1, "%s: %s", program_invocation_short_name, kind);
    if (n < 0) return;
    size_t used = std::min(static_cast<size_t>(n), sizeof(line) - 2);
    int m = std::vsnprintf(line + used, sizeof(line) - 1 - used, fmt, args);
    if (m > 0) used = std::min(used + static_cast<size_t>(m), sizeof(line) - 2);
    // A log has one record per line, whatever the text contains.
    for (size_t i = 0; i < used; i++)
        if (static_cast<unsigned char>(line[i]) < 0x20 && line[i] != '\t') line[i] = ' ';
    line[used++] = '\n';
    detail::writeAll(STDERR_FILENO, line, used);        // one write keeps lines whole
}
void logError(const char* fmt, ...)
{
    int saved = errno;
    va_list args;
    va_start(args, fmt);
    logLine("error: ", fmt, args);
    va_end(args);
    errno = saved;
}
void logInfo(const char* fmt, ...)
{
    int saved = errno;
    va_list args;
    va_start(args, fmt);
    logLine("", fmt, args);
    va_end(args);
    errno = saved;
}

// --- Local sockets -------------------------------------------------------------

namespace detail {

int waitReadable(int fd, int timeoutMs)
{
    uint64_t end = nowMs() + static_cast<uint64_t>(std::max(timeoutMs, 0));
    for (;;) {
        uint64_t now = nowMs();
        struct pollfd p = {fd, POLLIN, 0};
        int n = poll(&p, 1, timeoutMs < 0 ? -1 : end > now ? static_cast<int>(end - now) : 0);
        if (n >= 0) return n > 0;
        if (errno != EINTR) return -1;
    }
}

int connectUnix(const std::string& path, int type)
{
    struct sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    std::memcpy(address.sun_path, path.c_str(), path.size());
    Fd fd(socket(AF_UNIX, type | SOCK_CLOEXEC, 0));
    if (!fd.valid()) return -1;
    if (connect(fd.get(), reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) < 0) {
        int error = errno;
        fd.reset();
        errno = error;
        return -1;
    }
    return fd.release();
}

bool receivePacket(int fd, std::string* out, size_t limit)
{
    out->resize(limit);
    struct iovec part = {out->data(), out->size()};
    struct msghdr message = {};
    message.msg_iov = &part;
    message.msg_iovlen = 1;
    ssize_t n;
    do n = recvmsg(fd, &message, MSG_CMSG_CLOEXEC);
    while (n < 0 && errno == EINTR);
    if (n > 0 && message.msg_flags & MSG_TRUNC) errno = EMSGSIZE, n = -1;
    if (n == 0) errno = ECONNRESET;
    out->resize(n > 0 ? static_cast<size_t>(n) : 0);
    return n > 0;
}

}  // namespace detail

// --- Child processes --------------------------------------------------------------

using detail::Fd;

static std::string findProgram(const std::string& name)
{
    if (contains(name, "/")) return name;
    const char* path = std::getenv("PATH");
    for (const std::string& directory : split(path && *path ? path : "/System/Commands", ':', false)) {
        std::string full = pathJoin(directory, name);
        struct stat st;
        if (stat(full.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(full.c_str(), X_OK) == 0)
            return full;
    }
    return "";
}

CommandResult runCommand(const std::vector<std::string>& argv, const CommandOptions& options)
{
    CommandResult result;
    std::string program = argv.empty() ? "" : findProgram(argv[0]);
    if (program.empty()) {
        result.errors = format(tr("“%s” was not found."), argv.empty() ? "" : argv[0].c_str());
        if (!options.splitErrors) result.output = result.errors;
        return result;
    }

    // A socket instead of a pipe for the input: MSG_NOSIGNAL works on it, so a
    // child that exits early cannot kill us with SIGPIPE.
    Fd input, childInput, output[2], childOutput[2];
    int pair[2];
    bool ok = true;
    if (options.input.empty()) {
        childInput.reset(open("/dev/null", O_RDONLY | O_CLOEXEC));
        ok = childInput.valid();
    } else if ((ok = socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0)) {
        input.reset(pair[0]);
        childInput.reset(pair[1]);
        fcntl(input.get(), F_SETFL, O_NONBLOCK);
    }
    for (int i = 0; ok && i <= static_cast<int>(options.splitErrors); i++) {
        if (!(ok = pipe2(pair, O_CLOEXEC) == 0)) break;
        output[i].reset(pair[0]);
        childOutput[i].reset(pair[1]);
        fcntl(output[i].get(), F_SETFL, O_NONBLOCK);
    }

    pid_t pid = -1;
    if (ok) {
        std::vector<char*> args;
        for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
        args.push_back(nullptr);
        struct spawn_fdmap map[3] = {
            {childInput.get(), 0},
            {childOutput[0].get(), 1},
            {childOutput[options.splitErrors ? 1 : 0].get(), 2},
        };
        struct spawn_args spawn = {};
        spawn.path = program.c_str();
        spawn.argv = args.data();
        spawn.envp = environ;
        spawn.cwd = options.directory.empty() ? nullptr : options.directory.c_str();
        spawn.fdmap = map;
        spawn.nfdmap = 3;
        spawn.flags = SPAWN_SETPGID | SPAWN_DEFSIGNALS;     // a group, to stop all of it
        pid = minios_spawn(&spawn);
    }
    if (pid < 0) {
        result.errors = format("%s: %s", argv[0].c_str(), errorText(errno).c_str());
        if (!options.splitErrors) result.output = result.errors;
        return result;
    }
    childInput.reset();
    childOutput[0].reset();
    childOutput[1].reset();

    uint64_t deadline = options.timeoutMs > 0 ? nowMs() + static_cast<uint64_t>(options.timeoutMs) : 0;
    uint64_t drainUntil = 0;            // set once the child itself has exited
    size_t sent = 0;
    int status = 0;
    bool reaped = false;
    std::vector<char> buffer(16384);
    while (output[0].valid() || output[1].valid() || !reaped) {
        if (!reaped && waitpid(pid, &status, WNOHANG) == pid) {
            reaped = true;
            // A background grandchild may keep the pipe open for ever.
            drainUntil = nowMs() + 300;
        }
        uint64_t now = nowMs();
        if (reaped && now >= drainUntil) break;
        if (!reaped && deadline && now >= deadline) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            deadline = 0;
        }

        struct pollfd polls[3];
        nfds_t count = 0;
        for (Fd& fd : output)
            if (fd.valid()) polls[count++] = {fd.get(), POLLIN, 0};
        if (input.valid()) polls[count++] = {input.get(), POLLOUT, 0};
        // Usually the output closes when the child ends.  Otherwise its end is
        // noticed by looking now and then: SIGCHLD belongs to the caller.
        uint64_t wait = reaped || !(output[0].valid() || output[1].valid()) ? 5 : 100;
        if (!reaped && deadline) wait = std::min(wait, deadline - now);
        if (poll(polls, count, static_cast<int>(wait)) < 0 && errno != EINTR) break;

        for (int i = 0; i < 2; i++) {
            for (int turn = 0; turn < 32 && output[i].valid(); turn++) {
                ssize_t n = read(output[i].get(), buffer.data(), buffer.size());
                if (n < 0 && errno == EINTR) continue;
                if (n < 0 && errno == EAGAIN) break;
                if (n <= 0) {
                    output[i].reset();
                    break;
                }
                std::string& to = i ? result.errors : result.output;
                size_t room = options.outputLimit > to.size() ? options.outputLimit - to.size() : 0;
                to.append(buffer.data(), std::min(room, static_cast<size_t>(n)));
                if (!i && options.onOutput) options.onOutput(std::string(buffer.data(), static_cast<size_t>(n)));
            }
        }
        if (input.valid()) {
            ssize_t n = send(input.get(), options.input.data() + sent, options.input.size() - sent, MSG_NOSIGNAL);
            if (n > 0) sent += static_cast<size_t>(n);
            if ((n < 0 && errno != EAGAIN && errno != EINTR) || sent == options.input.size()) input.reset();
        }
    }
    if (!reaped) {
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
    result.status = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
    return result;
}

// --- Error texts ----------------------------------------------------------------------

std::string errorText(int error)
{
    switch (error) {
    case 0: return tr("Unknown error");
    case EPERM: return tr("The operation is not permitted");
    case EACCES: return tr("You do not have permission");
    case ENOENT: return tr("It does not exist");
    case EEXIST: return tr("It exists already");
    case ENOTDIR: return tr("It is not a folder");
    case EISDIR: return tr("It is a folder");
    case ENOTEMPTY: return tr("The folder is not empty");
    case ENOSPC: return tr("The disk is full");
    case EROFS: return tr("The disk is read-only");
    case EIO: return tr("The device reported an input/output error");
    case ENOMEM: return tr("There is not enough memory");
    case EBUSY: return tr("It is in use");
    case ENAMETOOLONG: return tr("The name is too long");
    case EINVAL: return tr("The value is not valid");
    case EFBIG: return tr("The file is too large");
    case ELOOP: return tr("There are too many symbolic links");
    case ENOEXEC: return tr("It is not a program for this computer");
    case ETIMEDOUT: return tr("It took too long");
    case ECONNREFUSED: return tr("The connection was refused");
    case ECONNRESET: return tr("The connection was closed");
    case ENETUNREACH: return tr("The network is not reachable");
    case EHOSTUNREACH: return tr("The computer is not reachable");
    default: return std::strerror(error);
    }
}

}  // namespace base
