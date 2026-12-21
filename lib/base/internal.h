// Helpers shared by the sources of lib/base; not part of the public interface.
#pragma once

#include <pthread.h>
#include <unistd.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace base::detail {

// Decodes the character at `pos` and moves past it.  Malformed bytes read as
// U+FFFD, one at a time, so every input makes progress.
uint32_t decodeUtf8(std::string_view text, size_t* pos);
void appendUtf8(std::string* out, uint32_t code);
uint32_t lowerCode(uint32_t code);
// Shortest text that reads back as the same double ("0.1", not "0.10000000000000001").
std::string numberText(double value);

struct Lock {
    explicit Lock(pthread_mutex_t* m) : mutex(m) { pthread_mutex_lock(m); }
    ~Lock() { pthread_mutex_unlock(mutex); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    pthread_mutex_t* mutex;
};

class Fd {
public:
    explicit Fd(int fd = -1) : fd_(fd) {}
    ~Fd() { reset(); }
    Fd(Fd&& other) noexcept : fd_(other.release()) {}
    Fd& operator=(Fd&& other) noexcept
    {
        if (this != &other) reset(other.release());
        return *this;
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    int get() const { return fd_; }
    bool valid() const { return fd_ >= 0; }
    int release() { return std::exchange(fd_, -1); }
    void reset(int fd = -1)
    {
        if (fd_ >= 0) ::close(fd_);
        fd_ = fd;
    }

private:
    int fd_;
};

bool writeAll(int fd, const char* data, size_t size);

struct ReplaceOptions {
    int mode = 0644;
    bool followLink = true;     // false: replace a symbolic link itself
    bool inheritOwner = false;  // root writing below someone's home directory
};
// The core of writeFile(): temporary file, fsync, rename, fsync of the directory.
bool replaceFile(const std::string& path, std::string_view data, const ReplaceOptions& options);

// An exclusive flock() on `path`, created when missing.  Never follows a link.
class FileLock {
public:
    explicit FileLock(const std::string& path, int mode = 0600);
    bool held() const { return fd_.valid(); }

private:
    Fd fd_;
};

// "Report.txt" -> {"Report", ".txt"}; ".tar.gz" and friends stay together.
std::pair<std::string, std::string> splitExtension(std::string_view name);

// Moves one item into `directory` as `name` (which must be free there), also
// between file systems.
bool moveItem(const std::string& source, const std::string& directory, const std::string& name,
              std::string* error);

// Connects a SOCK_SEQPACKET (or other) client socket, close-on-exec; -1 + errno.
int connectUnix(const std::string& path, int type);
// poll() for input that survives signals.  1 ready, 0 timeout, -1 error.
int waitReadable(int fd, int timeoutMs);
// One datagram; false on end of file, error or a truncated message.
bool receivePacket(int fd, std::string* out, size_t limit);

}  // namespace base::detail
