// Fixed QEMU user-network endpoints supplied by the local launcher.
#pragma once
#include <cstdint>
#include <string>

namespace pcbridge
{
inline constexpr char nativeCodexPath[] = "/System/Linux/bin/codex";
bool nativeCodex();
bool codexAvailable();

enum class Helper { Graphics, Video, Apps, Codex, Desktop, Steam, Wine };

struct Endpoint {
    int port = 0;
    std::string hello;
    explicit Endpoint(Helper service);
};

class HostLink
{
    int fd = -1;
    bool wait(short events, uint64_t until);

public:
    HostLink() = default;
    HostLink(const HostLink&) = delete;
    HostLink& operator=(const HostLink&) = delete;
    ~HostLink();
    int descriptor() const { return fd; }
    bool open(const Endpoint& host);
    bool transfer(void* buffer, size_t size, bool sending, uint64_t until);
};
}
