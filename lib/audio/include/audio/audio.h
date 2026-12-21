// Sound for applications: decoding files, playing through the sound service
// (services/audiod), interface sounds and volumes.  See docs/AUDIO.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace audio {

// The name under which this process appears in the volume control: its
// application id.  Default: the program's file name.
void setApplication(const std::string& id);

// --- Files -------------------------------------------------------------------
struct Info {
    std::string format;         // "WAV" "AIFF" "MP3" "FLAC" "Ogg Vorbis" "Ogg FLAC"
    std::string codec;          // "PCM" "IMA ADPCM" "MPEG-1 Layer III" ...
    int rate = 0;               // Hz
    int channels = 0;           // of read(): 1 or 2; more are mixed down to 2
    int sourceChannels = 0;
    int bits = 0;               // per sample, 0 for lossy formats
    int bitrate = 0;            // average, kbit/s
    int64_t frames = -1;        // -1 = unknown
    double duration() const { return frames >= 0 && rate ? double(frames) / rate : -1; }
};
struct Tags {
    std::string title, artist, album, albumArtist, date, genre, comment;
    int track = 0;
    std::string cover;          // the picture file (JPEG, PNG), "" if there is none
    std::string coverType;      // "image/jpeg"
};

class Decoder {
public:
    // By content, not by name.  nullptr: *error is a readable reason.
    static std::unique_ptr<Decoder> open(const std::string& path, std::string* error = nullptr);
    // The memory must stay valid while the decoder lives.
    static std::unique_ptr<Decoder> openMemory(const void* data, size_t size,
                                               std::string* error = nullptr);
    virtual ~Decoder();
    Decoder(const Decoder&) = delete;

    const Info& info() const { return info_; }
    const Tags& tags() const { return tags_; }
    // Interleaved frames; fewer than asked only at the end.  Damaged parts are
    // skipped or end the file.
    size_t read(float* out, size_t frames);
    size_t read(int16_t* out, size_t frames);       // rounded, limited
    // To an exact frame (limited to the length).
    bool seek(int64_t frame);
    int64_t position() const { return position_; }  // of the next frame

    struct FormatName { const char *name, *extensions; };
    static const std::vector<FormatName>& formats();

protected:
    Decoder() = default;
    virtual size_t decode(float* out, size_t frames) = 0;   // sourceChannels wide
    virtual bool seekTo(int64_t frame) = 0;
    Info info_;
    Tags tags_;
    bool vorbisOrder_ = false;  // channel order when there are more than two
private:
    int64_t position_ = 0;
    std::vector<float> wide_;
};

// --- Playing samples ---------------------------------------------------------
// Push: open(), write()...  or pull: open() with a callback, which a thread of
// the stream calls whenever there is room.  One thread writes; everything else
// may be called from any thread and does not wait.  When the service restarts,
// the stream reconnects by itself.
class Output {
public:
    // Fills `out` with up to `frames` interleaved frames and returns how many;
    // 0 ends the stream (it is drained, then finished() is true).
    using Callback = std::function<size_t(float* out, size_t frames)>;
    struct Options {
        int rate = 48000;       // 2000 .. 384000, converted by the service
        int channels = 2;       // 1, 2
        bool int16 = false;     // sample type in the ring; both write() work
        int bufferMs = 100;     // more = safer, less = lower latency (min. 15)
        int volume = 100;
        std::string title;
        Callback callback;
    };
    Output();
    ~Output();                                  // stops at once
    Output(const Output&) = delete;

    bool open(const Options& options, std::string* error = nullptr);
    void close();
    bool isOpen() const;

    // Copies frames, waiting for room up to timeoutMs (-1 = forever, 0 = not at
    // all).  Playing begins when half of the buffer is filled.  Returns the
    // frames taken; fewer mean timeout, close(), interrupt(), flush() or no service.
    size_t write(const float* frames, size_t count, int timeoutMs = -1);
    size_t write(const int16_t* frames, size_t count, int timeoutMs = -1);
    size_t room() const;                        // frames that fit without waiting
    size_t capacity() const;

    void play();                                // start now, or after pause()
    void pause();
    bool paused() const;
    void flush();                               // drops what was not heard yet
    // Waits until everything written has been heard.
    bool drain(int timeoutMs = -1);
    // Lets the stream finish after close() or the end of the process.
    void detach();
    bool finished() const;                      // drained
    void interrupt();                           // ends a waiting write() or drain()

    // Frames heard since open() or flush(), steadily advancing.
    int64_t position() const;
    double latency() const;                     // seconds from write() to the ear
    unsigned underruns() const;
    void setVolume(int percent);
    void setTitle(const std::string& title);
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

// --- Playing files -----------------------------------------------------------------
class Player {
public:
    enum State { Empty, Loading, Paused, Playing, Ended, Failed };
    // Callbacks run through `post`, which must arrange that its argument is
    // called in the owner's thread: [](auto f) { app.post(std::move(f)); }.
    // Nothing is called after the destructor.  Empty: called from the player's thread.
    using Post = std::function<void(std::function<void()>)>;
    explicit Player(Post post = {});
    ~Player();
    Player(const Player&) = delete;
    std::function<void()> onChange;             // state, or a finished load
    std::function<void()> onEnd;                // the file was played to its end

    // Returns at once; the file is opened by the player's thread (Loading).
    void load(const std::string& path, bool playNow = true);
    void play();                                // Ended: from the beginning
    void pause();
    void toggle();
    void stop();                                // forgets the file (Empty)
    void seek(double seconds);

    State state() const;
    std::string error() const;                  // Failed: readable reason
    std::string path() const;
    double position() const;                    // seconds
    double duration() const;                    // -1 = unknown
    Info info() const;
    Tags tags() const;
    void setVolume(int percent);                // of this player, 0..100
    int volume() const;
private:
    struct Impl;
    std::shared_ptr<Impl> p_;
};

// --- Interface sounds ------------------------------------------------------------
// "notification", "error", "trash", ...: /System/Library/Sounds/<name>.wav.
// Returns at once (or, with `wait`, when the sound was handed over; it is then
// heard even if the program ends).  False: switched off ("effects" in the
// preferences "sound") or no such sound.
bool playSound(const std::string& name, bool wait = false);

// --- Volumes -------------------------------------------------------------------------
// The user's master volume, kept in the preferences domain "sound".  With
// store = false it is only changed for the moment: for sliders being dragged.
int masterVolume();
bool masterMuted();
bool setMasterVolume(int percent, bool store = true);
bool setMasterMuted(bool muted);

struct AppVolume {
    std::string app, title;
    int uid = 0, pid = 0, volume = 100, streams = 0;
    bool muted = false, playing = false;
    float peak[2] = {0, 0};
};
struct Status {
    bool service = false;       // the sound service answers
    bool device = false;        // sound can be heard
    bool busy = false;          // the device is used by another program
    std::string deviceName;
    bool active = false;        // the output is running
    int rate = 0, volume = 0, latencyMs = 0, settingsUid = 0;
    bool muted = false;
    float peak[2] = {0, 0};     // 0..1
    std::vector<AppVolume> apps;
};
// A connection for control panels and meters.
class Control {
public:
    Control();
    ~Control();
    Control(const Control&) = delete;
    Status status();
    bool setAppVolume(const std::string& app, int percent, bool muted, int uid = -1);
    // Readable when something changed: call acknowledge(), then status().
    int watchFd();
    bool acknowledge();
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};
Status status();                                // once

}  // namespace audio
