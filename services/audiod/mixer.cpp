#include "mixer.h"

#include <sys/socket.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>

namespace audiod {

namespace {

constexpr float kFadeSeconds = 0.008f;          // pause, flush, end of a program
constexpr float kGainSeconds = 0.025f;          // a volume from 0 to 100
constexpr float kTailSeconds = 0.003f;          // after a sudden end of the data
constexpr float kKnee = 0.8f;
constexpr uint32_t kStarvedLimit = 5;           // seconds

inline void approach(float* value, float target, float step)
{
    if (*value < target) *value = std::min(*value + step, target);
    else if (*value > target) *value = std::max(*value - step, target);
}

void sendEvent(Stream& s, uint32_t op, bool* pending)
{
    if (s.socket < 0) {
        *pending = false;
        return;
    }
    luma_audio_reply event = {op, 0, {0, 0}};
    ssize_t n = send(s.socket, &event, sizeof(event), MSG_DONTWAIT | MSG_NOSIGNAL);
    // A full queue means that the program does not read: try again later.
    *pending = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS);
}

}  // namespace

float volumeGain(uint32_t percent)
{
    float v = float(std::min(percent, 100u)) / 100.0f;
    return v * v;
}

float softClip(float v, float knee)
{
    float a = std::fabs(v);
    if (a <= knee && a <= 1.0f) return v;
    if (knee < 0.999f) a = std::min(1.0f, knee + (1 - knee) * std::tanh((a - knee) / (1 - knee)));
    else a = std::min(a, 1.0f);
    return v < 0 ? -a : a;
}

// ---------------------------------------------------------------------------
void Stream::setState(luma_audio_state state)
{
    state_ = state;
    ring->setState(state);
}

void Stream::start()
{
    if (vanish_) return;
    if (!playing()) {
        if (state_ == LUMA_AUDIO_FINISHED && padded_) resampler_.reset(), padded_ = false;
        starvedFor_ = 0;
        setState(draining_ ? LUMA_AUDIO_DRAINING : LUMA_AUDIO_PLAYING);
    }
    fadeOut_ = paused_ = false;
}

void Stream::pause()
{
    paused_ = true;
    if (playing()) fadeOut_ = true;
}

void Stream::flush(uint32_t index)
{
    if (index - ring->readIndex() > ring->available()) return;
    flushIndex_ = index;
    draining_ = drainedPending_ = false;
    if (state_ == LUMA_AUDIO_DRAINING) setState(LUMA_AUDIO_PLAYING);
    if (state_ == LUMA_AUDIO_FINISHED) setState(LUMA_AUDIO_STOPPED);
    flushing_ = true;
    if (!playing()) dropFlushed();              // the mixer may be asleep
}

void Stream::dropFlushed()
{
    ring->skipTo(flushIndex_);
    resampler_.reset();
    flushing_ = padded_ = false;
    starved_ = true;                            // wait for data without complaint
    fade_ = 0;
    ring->publish(time_, 0);
    if (ring->takeWaiter()) sendEvent(*this, LUMA_AUDIO_ROOM, &wakePending_);
}

void Stream::drain()
{
    if (vanish_ || state_ == LUMA_AUDIO_FINISHED) return;
    draining_ = true;
    if (state_ == LUMA_AUDIO_PLAYING) setState(LUMA_AUDIO_DRAINING);
    else if (!paused_) start();
}

void Stream::vanish()
{
    vanish_ = true;
    socket = -1;
}

bool Stream::audible() const
{
    return playing() || drainedPending_ ||
           std::fabs(tail_[0]) + std::fabs(tail_[1]) > 0;
}

// ---------------------------------------------------------------------------
void Mixer::setRate(int rate)
{
    rate_ = std::clamp(rate, 8000, 192000);
}

void Mixer::setMaster(uint32_t volume, bool muted)
{
    volume = std::min(volume, 100u);
    if (volume != volume_ || muted != muted_) changes++;
    volume_ = volume, muted_ = muted;
}

bool Mixer::active() const
{
    for (auto& s : streams_)
        if (s->audible() || s->vanish_) return true;
    return false;
}

std::vector<std::unique_ptr<Stream>> Mixer::takeDead()
{
    std::vector<std::unique_ptr<Stream>> dead;
    for (size_t i = 0; i < streams_.size();) {
        if (streams_[i]->dead_) {
            dead.push_back(std::move(streams_[i]));
            streams_.erase(streams_.begin() + long(i));
        } else {
            i++;
        }
    }
    return dead;
}

// Returns whether the stream added sound.
bool Mixer::mixStream(Stream& s, float* out, size_t frames, uint64_t now, uint32_t delay)
{
    SharedRing& ring = *s.ring;
    if (s.mixRate_ != rate_) {                  // new, or the device changed
        s.resampler_.configure(int(s.rate), rate_, int(s.channels));
        s.mixRate_ = rate_;
    }
    float decay = std::exp(-1.0f / (kTailSeconds * float(rate_)));
    float fadeStep = 1.0f / (kFadeSeconds * float(rate_));
    float gainStep = 1.0f / (kGainSeconds * float(rate_));
    float target = s.volume * s.appVolume;
    if (s.gain_ < 0) s.gain_ = target;

    bool playing = s.playing();
    if (ring.broken()) s.vanish_ = true, playing = false;
    // Nothing left that could be heard, not even a fading tail.
    bool quiet = s.fade_ <= 0 ||
                 ((!playing || s.starved_) && s.tail_[0] == 0 && s.tail_[1] == 0);
    if (s.vanish_ && quiet) s.dead_ = true, changes++;
    if (s.flushing_ && quiet) s.dropFlushed();
    if (playing && s.fadeOut_ && quiet) {
        s.setState(LUMA_AUDIO_STOPPED);
        s.fadeOut_ = false;
        s.fade_ = 0;
        playing = false;
        changes++;
    }

    size_t got = 0;
    if (playing && !s.dead_) {
        uint32_t need = uint32_t(s.resampler_.needed(frames));
        uint32_t there = ring.available();
        if (s.flushing_) there = std::min(there, s.flushIndex_ - ring.readIndex());
        uint32_t n = std::min(need, there);
        if (n) {
            in_.resize(size_t(n) * s.channels);
            ring.take(in_.data(), n);
            s.resampler_.push(in_.data(), n);
        }
        if (n == there && n < need && s.state_ == LUMA_AUDIO_DRAINING && !s.padded_) {
            s.resampler_.pushSilence(s.resampler_.lookahead());
            s.padded_ = true;
        }
        block_.resize(frames * 2);
        got = s.resampler_.pull(block_.data(), frames);
        if (s.channels == 1)
            for (size_t i = got; i-- > 0;) block_[2 * i] = block_[2 * i + 1] = block_[i];
        if (got && s.starved_) s.starved_ = false, s.starvedFor_ = 0, changes++;
    }

    float level[2] = {0, 0};
    bool fadeDown = s.fadeOut_ || s.flushing_ || s.vanish_;
    for (size_t i = 0; i < frames; i++) {
        float v[2] = {0, 0};
        if (i < got) {
            float g = s.gain_ * s.fade_;
            v[0] = block_[2 * i] * g, v[1] = block_[2 * i + 1] * g;
            if (s.gain_ != target) approach(&s.gain_, target, gainStep);
            if (s.fade_ != float(!fadeDown)) approach(&s.fade_, float(!fadeDown), fadeStep);
        } else if (i == got) {
            // The data ends here.  Instead of jumping to zero, which clicks, the
            // last value dies away.
            for (int c = 0; c < 2; c++)
                if (got || s.last_[c] != 0) s.tail_[c] = s.last_[c], s.last_[c] = 0;
            if (fadeDown) s.fade_ = 0;
        }
        for (int c = 0; c < 2; c++) {
            if (i < got) {
                s.last_[c] = v[c];
            } else if (s.tail_[c] != 0) {
                s.tail_[c] *= decay;
                if (std::fabs(s.tail_[c]) < 1e-5f) s.tail_[c] = 0;
                v[c] = s.tail_[c];
            }
            out[2 * i + size_t(c)] += v[c];
            level[c] = std::max(level[c], std::fabs(v[c]));
        }
    }
    if (got == frames) s.tail_[0] = s.tail_[1] = 0;
    if (got) s.end_ = mixed_ + got;

    if (playing && got < frames && !s.dead_) {
        if (s.state_ == LUMA_AUDIO_DRAINING && s.padded_) {
            s.setState(LUMA_AUDIO_FINISHED);
            s.draining_ = false;
            s.drainedPending_ = true;
            s.starved_ = true;
            changes++;
        } else {
            if (!s.starved_) {
                if (!s.flushing_) ring.countUnderrun();
                s.starved_ = true;
                s.fade_ = 0;                    // new data fades in
                changes++;
            }
            s.starvedFor_ += uint32_t(frames);
            if (s.starvedFor_ >= kStarvedLimit * uint32_t(rate_)) {
                s.setState(LUMA_AUDIO_STOPPED);
                // The program stores `write` and then reads the state, here it
                // is the other way round: one of the two sees the other.
                std::atomic_thread_fence(std::memory_order_seq_cst);
                if (ring.available()) s.setState(LUMA_AUDIO_PLAYING), s.starvedFor_ = 0;
            }
        }
    }
    float fall = std::pow(0.1f, float(frames) / float(rate_));      // 20 dB per second
    for (int c = 0; c < 2; c++) s.peak[c] = std::max(level[c], s.peak[c] * fall);

    // What the ear has not heard yet: the end of this stream in the device.
    s.time_ = now;
    uint64_t heard = mixed_ > delay ? mixed_ - delay : 0;
    uint64_t left = s.end_ > heard ? s.end_ - heard : 0;
    uint64_t behind = left * s.rate / uint32_t(rate_) + (s.padded_ ? 0 : s.resampler_.pending());
    ring.publish(now, uint32_t(std::min<uint64_t>(behind, 0xffffffffu)));
    if (s.drainedPending_ && !left) {
        sendEvent(s, LUMA_AUDIO_DRAINED, &s.drainedPending_);
        if (s.vanish_ || s.socket < 0) s.dead_ = true, changes++;
    }
    if (s.wakePending_ || ring.takeWaiter()) sendEvent(s, LUMA_AUDIO_ROOM, &s.wakePending_);
    return level[0] > 0 || level[1] > 0;
}

void Mixer::silence()
{
    peak[0] = peak[1] = 0;
    for (auto& s : streams_) s->peak[0] = s->peak[1] = 0;
    changes++;
}

void Mixer::mix(float* out, size_t frames, uint64_t now, uint32_t delay)
{
    std::fill(out, out + 2 * frames, 0.0f);
    int sounding = 0;
    for (auto& s : streams_)
        if (!s->dead_) sounding += mixStream(*s, out, frames, now, delay);

    float target = muted_ ? 0 : volumeGain(volume_);
    if (master_ < 0) master_ = target;
    float step = 1.0f / (kGainSeconds * float(rate_));
    // One stream cannot exceed full scale, so its peaks are left alone; the
    // knee moves in gently when a second one joins.
    float knee = sounding > 1 ? kKnee : 1.0f, kneeStep = (1 - kKnee) / (kFadeSeconds * float(rate_));
    float level[2] = {0, 0};
    for (size_t i = 0; i < frames; i++) {
        if (master_ != target) approach(&master_, target, step);
        if (knee_ != knee) approach(&knee_, knee, kneeStep);
        for (size_t c = 0; c < 2; c++) {
            float v = softClip(out[2 * i + c] * master_, knee_);
            out[2 * i + c] = v;
            level[c] = std::max(level[c], std::fabs(v));
        }
    }
    float fall = std::pow(0.1f, float(frames) / float(rate_));
    for (int c = 0; c < 2; c++) peak[c] = std::max(level[c], peak[c] * fall);
    mixed_ += frames;
}

}  // namespace audiod
