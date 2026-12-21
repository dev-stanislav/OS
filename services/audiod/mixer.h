// Mixing: pure signal processing without threads, sockets or devices.
#pragma once

#include <audio/dsp.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ring.h"

namespace audiod {

float volumeGain(uint32_t percent);             // (percent / 100)^2, limited to 100

struct Stream {
    // --- set up by the server
    uint32_t id = 0;
    uint32_t uid = 0, pid = 0;
    std::string app, title;
    uint32_t rate = 48000, channels = 2;
    std::unique_ptr<SharedRing> ring;
    float volume = 1, appVolume = 1;            // gains, reached smoothly
    int socket = -1;                            // for events; -1 = program is gone

    // --- requests (Mixer decides when they are done)
    void start();
    void pause();
    void flush(uint32_t index);
    void drain();
    void vanish();                              // fade out, then remove

    bool audible() const;                       // is, or will soon be, making sound
    luma_audio_state state() const { return state_; }
    float peak[2] = {0, 0};

private:
    friend class Mixer;
    void setState(luma_audio_state state);
    void dropFlushed();
    bool playing() const { return state_ == LUMA_AUDIO_PLAYING || state_ == LUMA_AUDIO_DRAINING; }
    luma_audio_state state_ = LUMA_AUDIO_STOPPED;
    audio::Resampler resampler_;
    int mixRate_ = 0;
    float gain_ = -1, fade_ = 1;                // gain_ < 0: not started yet
    bool fadeOut_ = false, paused_ = false, draining_ = false;
    bool flushing_ = false, vanish_ = false, dead_ = false;
    uint32_t flushIndex_ = 0;
    bool starved_ = true, padded_ = false;
    uint32_t starvedFor_ = 0;                   // output frames
    float last_[2] = {0, 0}, tail_[2] = {0, 0};
    uint64_t time_ = 0;                         // of the last mix, ns
    uint64_t end_ = 0;                          // mix time after the last real frame
    bool drainedPending_ = false, wakePending_ = false;
};

class Mixer {
public:
    void setRate(int rate);
    int rate() const { return rate_; }
    void setMaster(uint32_t volume, bool muted);
    uint32_t masterVolume() const { return volume_; }
    bool masterMuted() const { return muted_; }

    std::vector<std::unique_ptr<Stream>>& streams() { return streams_; }
    bool active() const;                        // something to play
    // Adds up the next frames (stereo, limited to -1..1).  `delay` frames mixed
    // before are still waiting in the device at the time `now`.
    void mix(float* out, size_t frames, uint64_t now, uint32_t delay);
    // Streams that ended or broke; their memory is released by the caller.
    std::vector<std::unique_ptr<Stream>> takeDead();
    void silence();                             // the device was switched off
    // Counts changes that control panels want to know.
    uint32_t changes = 0;
    float peak[2] = {0, 0};

private:
    bool mixStream(Stream& s, float* out, size_t frames, uint64_t now, uint32_t delay);
    int rate_ = 48000;
    uint64_t mixed_ = 0;
    uint32_t volume_ = 70;
    bool muted_ = false;
    float master_ = -1, knee_ = 1;
    std::vector<std::unique_ptr<Stream>> streams_;
    std::vector<float> in_, block_;
};

// Never lets anything beyond 1.0 through.  Below `knee` nothing changes; above,
// the curve bends smoothly towards 1.0.  A knee of 1 only cuts.
float softClip(float v, float knee);

}  // namespace audiod
