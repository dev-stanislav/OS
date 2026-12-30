#include <pcbridge/link.h>
#include <base/strings.h>
#include <base/system.h>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdlib>
#include <minios.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace pcbridge
{
bool nativeCodex()
{
#ifdef __x86_64__
    return access(nativeCodexPath, X_OK) == 0;
#else
    return false;
#endif
}

bool codexAvailable()
{
    return nativeCodex() || Endpoint(Helper::Codex).port;
}

// No HTML, script or remote URL can select a socket address or the key.
Endpoint::Endpoint(Helper service)
{
    std::string key, magic;
    switch (service) {
    case Helper::Graphics: key = "ripplegl="; magic = "RGL2"; break;
    case Helper::Video: key = "rippleview="; magic = "RPV1"; break;
    case Helper::Apps: key = "pcapps="; magic = "PCA1"; break;
    case Helper::Codex: key = "codexvm="; magic = "CXT1"; break;
    case Helper::Desktop: key = "desktopvm="; magic = "LXA1"; break;
    case Helper::Steam: key = "steamvm="; magic = "SVM1"; break;
    case Helper::Wine: key = "winevm="; magic = "WVM1"; break;
    default: return;
    }
    char args[2048] = {};
    auto size = minios_sysinfo(SYSINFO_CMDLINE, args, sizeof(args), 0);
    if (size <= 0 || size > ssize_t(sizeof(args) - 1)) return;
    for (const auto& item : base::split(args, ' ')) {
        if (!base::startsWith(item, key)) continue;
        auto parts = base::split(item.substr(key.size()), ',');
        if (parts.size() != 2 || parts[0].empty() || parts[0].size() > 5 || parts[1].size() != 32) return;
        for (char c : parts[0])
            if (c < '0' || c > '9') return;
        for (char c : parts[1])
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return;
        int value = atoi(parts[0].c_str());
        if (value > 1023 && value <= 65535) {
            port = value;
            hello = magic + parts[1];
        }
        return;
    }
}

HostLink::~HostLink()
{
    if (fd >= 0) close(fd);
}

bool HostLink::wait(short events, uint64_t until)
{
    auto now = base::nowMs();
    pollfd item{fd, events, 0};
    return now < until && poll(&item, 1, int(until - now)) > 0 && (item.revents & events);
}

bool HostLink::open(const Endpoint& host)
{
    if (!host.port) return false;
    fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return false;
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(host.port);
    dest.sin_addr.s_addr = htonl(0x0a000202); // QEMU user-mode networking gateway
    if (connect(fd, reinterpret_cast<sockaddr*>(&dest), sizeof(dest)) < 0) {
        int error = 0;
        socklen_t n = sizeof(error);
        if ((errno != EINPROGRESS && errno != EINTR) || !wait(POLLOUT, base::nowMs() + 600) ||
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &n) < 0 || error)
            return false;
    }
    int on = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    return true;
}

bool HostLink::transfer(void* buffer, size_t size, bool sending, uint64_t until)
{
    auto* p = static_cast<char*>(buffer);
    while (size && base::nowMs() < until) {
        auto n = sending ? send(fd, p, size, MSG_DONTWAIT | MSG_NOSIGNAL) : recv(fd, p, size, MSG_DONTWAIT);
        if (n > 0) {
            size -= n;
            p += n;
        } else if (n < 0 && (errno == EINTR || (errno == EAGAIN && wait(sending ? POLLOUT : POLLIN, until)))) {
            continue;
        } else
            return false;
    }
    return !size;
}
}
