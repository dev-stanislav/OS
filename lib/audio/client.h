// A connection to the sound service.
#pragma once

#include <luma/audio.h>

#include <string>

namespace audio {

uint64_t monotonicNs();
std::string applicationName();
void setText(char (&field)[LUMA_AUDIO_NAME], const std::string& text);

class Connection {
public:
    ~Connection() { close(); }
    Connection() = default;
    Connection(const Connection&) = delete;
    bool open(std::string* error);
    void close();
    int fd() const { return fd_; }

    bool send(uint32_t op, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0);
    bool send(luma_audio_request& request);
    // Waits for the answer to `op`, passing over events (LUMA_AUDIO_CHANGED is
    // remembered in `changed`).  Returns its length, or -errno.  A descriptor
    // that comes along is stored in *descriptor.
    long answer(uint32_t op, void* buffer, size_t size, int* descriptor = nullptr);
    // The next event without waiting: its op, 0 = none, -1 = connection lost.
    int event();
    bool changed = false;

private:
    int fd_ = -1;
};

}  // namespace audio
