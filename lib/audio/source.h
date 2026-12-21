// Bytes of a sound file, from disk or memory.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

namespace audio {

class Source {
public:
    Source(const void* data, size_t size)
        : data_(static_cast<const uint8_t*>(data)), size_(size) {}
    explicit Source(FILE* f) : file_(f)
    {
        if (!fseeko(f, 0, SEEK_END)) {
            off_t end = ftello(f);
            size_ = end > 0 ? uint64_t(end) : 0;
        }
        rewind(f);
    }
    ~Source() { if (file_) fclose(file_); }
    Source(const Source&) = delete;

    size_t read(void* out, size_t n)
    {
        if (file_) return n ? fread(out, 1, n, file_) : 0;
        n = size_t(std::min<uint64_t>(n, size_ - pos_));
        if (n) memcpy(out, data_ + pos_, n);
        pos_ += n;
        return n;
    }
    bool seek(uint64_t to)
    {
        if (to > size_) return false;
        if (file_) return !fseeko(file_, off_t(to), SEEK_SET);
        pos_ = to;
        return true;
    }
    uint64_t tell() const { return file_ ? uint64_t(std::max<off_t>(ftello(file_), 0)) : pos_; }
    uint64_t size() const { return size_; }
    bool readAt(uint64_t at, void* out, size_t n) { return seek(at) && read(out, n) == n; }
    FILE* file() const { return file_; }
    const uint8_t* data() const { return data_; }       // nullptr for files

private:
    FILE* file_ = nullptr;
    const uint8_t* data_ = nullptr;
    uint64_t size_ = 0, pos_ = 0;
};

inline uint32_t le16(const uint8_t* p) { return uint32_t(p[0] | p[1] << 8); }
inline uint32_t le32(const uint8_t* p) { return le16(p) | le16(p + 2) << 16; }
inline uint32_t be16(const uint8_t* p) { return uint32_t(p[0] << 8 | p[1]); }
inline uint32_t be32(const uint8_t* p) { return be16(p) << 16 | be16(p + 2); }

}  // namespace audio
