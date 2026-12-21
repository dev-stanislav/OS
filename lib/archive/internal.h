// Shared by the parts of the archive library.
#pragma once

#include <archive/archive.h>
#include <archive/deflate.h>

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace archive {

class File {                                    // closes itself
public:
    File() = default;
    explicit File(int fd) : fd_(fd) {}
    ~File() { reset(); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    void reset(int fd = -1) { if (fd_ >= 0) close(fd_); fd_ = fd; }
    int get() const { return fd_; }
    bool readAt(uint64_t offset, void* buf, size_t size) const;     // all or nothing
    ssize_t readSome(uint64_t offset, void* buf, size_t size) const;
    uint64_t size() const;
private:
    int fd_ = -1;
};

bool writeAll(int fd, const void* data, size_t size);
inline bool set(std::string* error, const std::string& text)
{
    if (error) *error = text;
    return false;
}
std::string errnoText(const std::string& path);
bool validUtf8(std::string_view text);

inline uint32_t le16(const uint8_t* p) { return p[0] | p[1] << 8; }
inline uint32_t le32(const uint8_t* p) { return le16(p) | le16(p + 2) << 16; }
inline uint64_t le64(const uint8_t* p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

std::unique_ptr<Reader> openZip(const std::string& path, std::string* error, const Limits& limits);
std::unique_ptr<Reader> openTar(const std::string& path, bool compressed, std::string* error,
                                const Limits& limits);
std::unique_ptr<Reader> openGzip(const std::string& path, std::string* error, const Limits& limits);
std::unique_ptr<Writer> newZipWriter();
std::unique_ptr<Writer> newTarWriter(bool compressed);

// Sequential decompression of a (multi-member) gzip file.
class GzipStream {
public:
    GzipStream() = default;
    ~GzipStream() { arc_inflate_free(inflate_); }
    bool open(int fd, uint64_t size);
    // 0 = end, -1 = error(); fills the buffer as far as possible.
    ssize_t read(void* buf, size_t size);
    const std::string& error() const { return error_; }
    std::string name() const { return name_; }
    uint32_t mtime() const { return mtime_; }
private:
    int fd_ = -1;
    uint64_t offset_ = 0, fileSize_ = 0;
    arc_inflate* inflate_ = nullptr;
    bool end_ = false, first_ = true;
    std::string error_, name_;
    uint32_t mtime_ = 0;
    std::vector<uint8_t> buffer_;
    const uint8_t* in_ = nullptr;
    size_t left_ = 0;
    bool fill();
};

}  // namespace archive
