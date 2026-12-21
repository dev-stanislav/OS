#include "output.h"

#include <fcntl.h>
#include <minios/audio.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>

namespace audiod {

uint64_t nowNs()
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000000u + uint64_t(t.tv_nsec);
}

namespace {

class Device final : public Output {
public:
    explicit Device(int fd) : fd_(fd) { real = true; }
    ~Device() override
    {
        // Whatever is queued is silence by now, or nobody waits for it.
        ioctl(fd_, AUDIO_STOP, 0);
        close(fd_);
    }
    bool setup(int* error)
    {
        struct audio_info info;
        memset(&info, 0, sizeof(info));
        if (ioctl(fd_, AUDIO_GETINFO, &info) < 0) return *error = errno, false;
        info.rate = 48000, info.channels = 2, info.bits = 16;
        if (ioctl(fd_, AUDIO_SETFORMAT, &info) < 0) return *error = errno, false;
        if (info.bits != 16 || info.channels < 1 || info.channels > 2 || info.rate < 8000 ||
            info.rate > 192000)
            return *error = ENOTSUP, false;
        rate = int(info.rate), channels = int(info.channels);
        int bytes = channels * 2;
        buffer = int(std::min(info.buffer_bytes, 1u << 26)) / bytes;
        if (!buffer) buffer = rate / 5;
        period = std::clamp(int(std::min(info.period_bytes, 1u << 26)) / bytes, 1, buffer);
        // kernel/drivers/audio copies four periods ahead into the memory that the
        // hardware reads.  Sound that is not queued beyond them comes too late.
        lead = 4 * period;
        name.assign(info.driver, strnlen(info.driver, sizeof(info.driver)));
        // The volume is applied in the mix, where it can change smoothly.
        ioctl(fd_, AUDIO_SETVOLUME, 100);
        ioctl(fd_, AUDIO_SETMUTE, 0);
        return true;
    }
    int delay() override
    {
        uint32_t bytes = 0;
        if (ioctl(fd_, AUDIO_GETDELAY, &bytes) < 0) return errno == EINTR ? 0 : -1;
        return int(bytes) / (channels * 2);
    }
    bool write(const int16_t* frames, int count) override
    {
        auto p = reinterpret_cast<const char*>(frames);
        size_t left = size_t(count) * size_t(channels) * 2;
        while (left) {
            ssize_t n = ::write(fd_, p, left);
            if (n > 0) {
                p += n, left -= size_t(n);
            } else if (n < 0 && errno == EAGAIN) {
                struct pollfd wait = {fd_, POLLOUT, 0};
                if (poll(&wait, 1, 1000) <= 0) return false;    // stuck hardware
            } else if (n == 0 || errno != EINTR) {
                return false;
            }
        }
        return true;
    }

private:
    int fd_;
};

// Consumes frames at the speed of the clock.
class Clocked : public Output {
public:
    int delay() override
    {
        uint64_t now = nowNs();
        if (!start_) return 0;
        uint64_t played = (now - start_) / 1000 * uint64_t(rate) / 1000000;
        if (played >= written_) start_ = 0, written_ = 0;       // ran empty: begin anew
        return int(written_ ? written_ - played : 0);
    }
    bool write(const int16_t*, int count) override
    {
        if (!start_) start_ = nowNs();
        written_ += uint64_t(count);
        return true;
    }

private:
    uint64_t start_ = 0, written_ = 0;
};

class WavFile final : public Clocked {
public:
    explicit WavFile(FILE* f) : file_(f) { header(); }
    ~WavFile() override
    {
        header();
        fclose(file_);
    }
    bool write(const int16_t* frames, int count) override
    {
        size_t bytes = size_t(count) * 4;
        if (total_ + bytes > 0x7ffffff0u) return Clocked::write(frames, count);  // full
        if (fwrite(frames, 1, bytes, file_) != bytes) return false;
        total_ += uint32_t(bytes);
        // The header is always right, however the service ends.
        header();
        return Clocked::write(frames, count) && !fflush(file_);
    }

private:
    void header()
    {
        uint32_t r = uint32_t(rate);
        auto le = [](uint8_t* p, uint32_t v) {
            for (int i = 0; i < 4; i++) p[i] = uint8_t(v >> (8 * i));
        };
        uint8_t h[44] = "RIFF....WAVEfmt \x10\0\0\0\x01\0\x02\0........\x04\0\x10\0data...";
        le(h + 4, 36 + total_), le(h + 24, r), le(h + 28, r * 4), le(h + 40, total_);
        fseek(file_, 0, SEEK_SET);
        fwrite(h, 1, sizeof(h), file_);
        fseek(file_, 0, SEEK_END);
    }
    FILE* file_;
    uint32_t total_ = 0;
};

}  // namespace

std::unique_ptr<Output> openDevice(const std::string& path, int* error)
{
    int fd = open(path.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return *error = errno, nullptr;
    auto device = std::make_unique<Device>(fd);
    if (!device->setup(error)) return nullptr;
    return device;
}

std::unique_ptr<Output> openNothing() { return std::make_unique<Clocked>(); }

std::unique_ptr<Output> openWavFile(const std::string& path, int rate, int* error)
{
    FILE* f = fopen(path.c_str(), "wb+");
    if (!f) return *error = errno, nullptr;
    auto out = std::make_unique<WavFile>(f);
    out->rate = rate;
    out->real = true;
    out->name = "file " + path.substr(path.rfind('/') + 1);
    return out;
}

}  // namespace audiod
