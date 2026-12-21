// The socket to the window server and shared memory.  Private to MiniKit.
#pragma once

#include <luma/protocol.h>
#include <minikit/types.h>

namespace mk {

class Connection {
public:
    ~Connection() { close(); }
    // The path from LUMA_DISPLAY or the standard one.  False + errno.
    bool open();
    void close();
    bool connected() const { return fd_ >= 0; }

    // Queued when the socket is full; a lost connection is reported by onLost.
    void send(const void* message, size_t size, int fd = -1);
    // Header, a fixed part and a variable part.
    void send(const void* fixed, size_t fixedSize, const void* tail, size_t tailSize, int fd = -1);
    bool flush();                               // writes what is queued

    // `fd` is -1 or closed after the call.
    std::function<void(const luma_header* message, size_t size, int fd)> onMessage;
    std::function<void(const char* reason)> onLost;

private:
    struct Packet {
        std::vector<uint8_t> bytes;
        int fd;
    };
    int sendNow(const void* data, size_t size, int fd);     // 1 sent, 0 full, -1 lost
    void ready();
    void lost(const char* reason);
    int fd_ = -1, watch_ = 0;
    std::vector<Packet> queue_;
    std::vector<uint8_t> buffer_;
};

struct SharedMemory {
    int fd = -1;
    void* data = nullptr;
    size_t size = 0;
    bool create(const char* name, size_t bytes);
    void release();
    void closeFd();
};

// Clipboard and drag contents.
bool packBundle(const DataBundle& bundle, luma_data* message, SharedMemory* memory);
DataBundle unpackBundle(const luma_data& message, int fd);      // fd -1: names only

template <class T>
T message(uint16_t type, uint32_t window = 0)
{
    T m = {};
    m.h.type = type;
    m.h.window = window;
    return m;
}
template <size_t N>
void copyText(char (&to)[N], const std::string& from)
{
    size_t n = std::min(from.size(), N - 1);
    // Never cut a UTF-8 sequence in half.
    if (n < from.size())
        while (n > 0 && (static_cast<unsigned char>(from[n]) & 0xc0) == 0x80) n--;
    for (size_t i = 0; i < n; i++) to[i] = from[i];
    to[n] = 0;
}
template <size_t N>
std::string readText(const char (&from)[N])
{
    size_t n = 0;
    while (n < N && from[n]) n++;
    return std::string(from, n);
}

}  // namespace mk
