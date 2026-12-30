// Prefer the system-installed Linux ELF on MiniOS x86-64. Remote kits
// retain their existing allowlisted commands and fixed arguments.
#include <pcbridge/apps.h>
#include <pcbridge/link.h>
#include <base/system.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <sys/stat.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace
{
struct Terminal {
    termios saved{};
    bool raw = false;

    bool activate()
    {
        if (!isatty(0) || !isatty(1) || tcgetattr(0, &saved)) return false;
        termios mode = saved;
        cfmakeraw(&mode);
        raw = tcsetattr(0, TCSANOW, &mode) == 0;
        return raw;
    }
    ~Terminal()
    {
        if (!raw) return;
        const char end[] = "\033[0m\033[?25h\033[?2004l\033[?1004l\r\n";
        write(1, end, sizeof(end) - 1);
        tcsetattr(0, TCSAFLUSH, &saved);
    }
};

int error(const char* text)
{
    fprintf(stderr, "codex: %s\r\n", text);
    return 1;
}

winsize dimensions()
{
    winsize size{};
    if (ioctl(1, TIOCGWINSZ, &size) || !size.ws_col || !size.ws_row) {
        size.ws_col = 80;
        size.ws_row = 24;
    }
    size.ws_row = std::clamp(int(size.ws_row), 8, 120);
    size.ws_col = std::clamp(int(size.ws_col), 20, 300);
    return size;
}

int console(const pcbridge::Endpoint& endpoint, unsigned mode)
{
    const bool interactive = mode == 0 || mode == 3 || mode == 4;
    if (interactive && (!isatty(0) || !isatty(1))) return error("Open an interactive terminal to run Codex.");
    auto size = dimensions();
    pcbridge::HostLink link;
    if (!link.open(endpoint)) return error("The Codex kit is unavailable. Restart MiniOS.");
    auto greeting = endpoint.hello;
    greeting += char(mode);
    for (int x : {size.ws_row, size.ws_col}) {
        greeting += char(x);
        greeting += char(x >> 8);
    }
    unsigned char answer[5]{};
    auto deadline = base::nowMs() + 7000;
    if (!link.transfer(greeting.data(), greeting.size(), true, deadline) ||
        !link.transfer(answer, sizeof(answer), false, deadline) || memcmp(answer, "CXT1", 4))
        return error("Could not contact the Codex kit.");
    if (answer[4] == 1) return error("Codex is already running in another terminal.");
    if (answer[4]) return error("Could not start the Codex VM. Check QEMU and the workspace image.");
    Terminal terminal;
    if (interactive) {
        puts(mode == 4 ? "Starting the Linux development terminal. /workspace is on a separate disk." :
                         "Starting Codex in Linux. /workspace is separate from the Windows file system.");
        fflush(stdout);
        if (!terminal.activate()) return error("Cannot enter terminal mode.");
    }
    auto started = base::nowMs();
    auto checkSize = started + 350;
    bool received = false;
    unsigned char buffer[8208];
    for (;;) {
        pollfd sources[] = {{link.descriptor(), POLLIN, 0}, {0, POLLIN, 0}};
        int rc = poll(sources, interactive ? 2 : 1, interactive ? 350 : 100000);
        if (rc < 0 && errno == EINTR) continue;
        auto now = base::nowMs();
        if (rc < 0 || (!rc && (!interactive || (!received && now - started >= 100000))))
            return error("Codex did not respond.");
        if (interactive && now >= checkSize) {
            auto next = dimensions();
            if (next.ws_row != size.ws_row || next.ws_col != size.ws_col) {
                uint16_t resize[] = {0, next.ws_row, next.ws_col};
                if (!link.transfer(resize, sizeof(resize), true, now + 5000)) return 1;
                size = next;
            }
            checkSize = now + 350;
        }
        if (sources[0].revents) {
            uint16_t n = 0;
            auto until = base::nowMs() + 10000;
            if (!link.transfer(&n, sizeof(n), false, until) || n > sizeof(buffer) ||
                !link.transfer(buffer, n ? n : 1, false, until)) return error("Codex console disconnected.");
            if (!n) return buffer[0];
            received = true;
            if (!interactive) {
                unsigned k = 0;
                for (unsigned i = 0; i < n; ++i) if (buffer[i] != '\r') buffer[k++] = buffer[i];
                n = k;
            }
            for (unsigned sent = 0; sent < n;) {
                auto count = write(1, buffer + sent, n - sent);
                if (count < 0 && errno == EINTR) continue;
                if (count <= 0) return 1;
                sent += unsigned(count);
            }
        }
        if (interactive && sources[1].revents) {
            auto n = read(0, buffer + 2, 4096);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n <= 0) return 1;
            buffer[0] = n & 255;
            buffer[1] = n >> 8;
            if (!link.transfer(buffer, n + 2, true, base::nowMs() + 5000)) return 1;
        }
    }
}
}

static int local(int argc, char** argv, const std::string& option)
{
    if (option == "--status") {
        puts("Codex CLI: MiniOS x86-64 (native ELF)");
        return 0;
    }
    if (option == "--dev") {
        execl("/System/Commands/sh", "sh", "-i", nullptr);
        perror("sh");
        return 1;
    }
    if (option == "--projects") {
        const char* home = getenv("HOME");
        if (!home || !*home) return error("Missing HOME directory.");
        std::string work = std::string(home) + "/Projects";
        if ((mkdir(work.c_str(), 0755) && errno != EEXIST) || chdir(work.c_str())) {
            perror(work.c_str());
            return 1;
        }
    }
    setenv("SHELL", "/System/Commands/sh", 1);
    setenv("SSL_CERT_FILE", "/System/Library/Certificates/ca.pem", 0);
    if (!getenv("TERM")) setenv("TERM", "xterm-256color", 1);
    if (argc == 1 || option == "--projects")
        execl(pcbridge::nativeCodexPath, "codex", "--no-daemon", nullptr);
    else
        execv(pcbridge::nativeCodexPath, argv);
    perror(pcbridge::nativeCodexPath);
    return 1;
}

int main(int argc, char** argv)
{
    std::string option = argc > 1 ? argv[1] : "";
    if (option != "--windows" && pcbridge::nativeCodex()) return local(argc, argv, option);
    pcbridge::Endpoint endpoint(pcbridge::Helper::Codex);
    if (argc > 2) return error("Use codex --help to list the supported options.");
    if (option == "--windows") return pcbridge::command(1, argv);
    if (option == "--status") {
        if (endpoint.port) { puts("Codex CLI: Linux kit installed"); return 0; }
        return pcbridge::command(argc, argv);
    }
    if (!endpoint.port) return pcbridge::command(argc, argv);
    if (option == "--dev") return console(endpoint, 4);
    if (option == "--projects") return console(endpoint, 3);
    if (option == "--version" || option == "-V") return console(endpoint, 1);
    if (option == "--help" || option == "-h") {
        puts("MiniOS: codex opens the Linux CLI. codex --windows opens a separate Windows console.");
        puts("Use codex --dev to open the Linux development terminal.");
        puts("Use codex --projects to choose a workspace folder or codex --status to check availability.");
        fflush(stdout);
        return console(endpoint, 2);
    }
    if (!option.empty()) return error("This launcher does not forward extra commands. Use codex --help.");
    return console(endpoint, 0);
}
