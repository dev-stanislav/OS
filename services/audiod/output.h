// Where the mix goes: the sound device, nowhere (in real time), or a WAV file.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace audiod {

class Output {
public:
    virtual ~Output() = default;
    // Frames written but not heard yet; negative = the device is gone.
    virtual int delay() = 0;
    virtual bool write(const int16_t* frames, int count) = 0;       // interleaved

    int rate = 48000, channels = 2;
    int period = 480;           // frames the hardware plays at a time
    int buffer = 48000;         // frames it can hold
    int lead = 0;               // frames the driver takes out of it in advance
    bool real = false;          // sound can be heard
    std::string name;
};

// nullptr: *error is an errno (ENOENT = no hardware, EBUSY = in use).
std::unique_ptr<Output> openDevice(const std::string& path, int* error);
std::unique_ptr<Output> openNothing();
// The mix as it would be heard, at the speed of a real device.
std::unique_ptr<Output> openWavFile(const std::string& path, int rate, int* error);

uint64_t nowNs();               // CLOCK_MONOTONIC

}  // namespace audiod
