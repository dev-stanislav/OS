#include "authd.h"

#include <base/files.h>

#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace authd {
namespace {

template <class T> std::vector<T> list(int what)
{
    size_t count = 0;
    std::vector<T> out;
    if (T* items = static_cast<T*>(minios_sysinfo_list(what, sizeof(T), 0, &count))) {
        out.assign(items, items + count);
        std::free(items);
    }
    return out;
}

class System : public Platform {
public:
    uint64_t now() override { return base::nowMs(); }
    bool setTime(int64_t unixSeconds) override
    {
        struct timespec ts = {};
        ts.tv_sec = static_cast<time_t>(unixSeconds);
        return clock_settime(CLOCK_REALTIME, &ts) == 0;
    }
    bool setHostname(const std::string& name) override { return sethostname(name.c_str(), name.size()) == 0; }
    bool timezoneExists(const std::string& name) override
    {
#ifdef __minios__
        const char* known;
        for (size_t i = 0; (known = minios_timezone_name(i)); i++)
            if (name == known) return true;
        return false;
#else
        return base::exists("/usr/share/zoneinfo/" + name);
#endif
    }
    std::string init(const std::string& request) override
    {
        struct sockaddr_un address = {};
        address.sun_family = AF_UNIX;
        std::string path = base::rootPath("/Temporary/run/init.sock");
        if (path.size() >= sizeof(address.sun_path)) return "";
        std::memcpy(address.sun_path, path.c_str(), path.size());
        int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (fd < 0) return "";
        struct timeval patience = {10, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof(patience));
        char answer[256];
        ssize_t n = -1;
        if (connect(fd, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) == 0 &&
            send(fd, request.data(), request.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(request.size()))
            do n = recv(fd, answer, sizeof(answer), 0);
            while (n < 0 && errno == EINTR);
        close(fd);
        return n > 0 ? std::string(answer, static_cast<size_t>(n)) : "";
    }
    bool mount(const std::string& device, const std::string& target, const char* type, uint32_t flags,
               const std::string& options) override
    {
        return minios_mount(device.c_str(), target.c_str(), type, flags, options.c_str()) == 0;
    }
    bool unmount(const std::string& target) override { return minios_umount(target.c_str(), 0) == 0; }
    std::vector<struct si_proc> processes() override { return list<struct si_proc>(SYSINFO_PROCS); }
    std::vector<struct si_netif> interfaces() override { return list<struct si_netif>(SYSINFO_NETIFS); }
    std::vector<struct si_blockdev> devices() override { return list<struct si_blockdev>(SYSINFO_BLOCKDEVS); }
    std::vector<struct si_mount> mounts() override { return list<struct si_mount>(SYSINFO_MOUNTS); }
    base::CommandResult run(const std::vector<std::string>& argv, const base::CommandOptions& options) override
    {
        return base::runCommand(argv, options);
    }
};

}  // namespace

Platform* systemPlatform()
{
    static System system;
    return &system;
}

}  // namespace authd
