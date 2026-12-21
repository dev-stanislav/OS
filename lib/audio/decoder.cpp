#include <audio/audio.h>
#include <audio/dsp.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "tags.h"
#include "wav.h"

#include "codec_flac.h"
#include "third_party/dr_flac/dr_flac.h"
#define MINIMP3_FLOAT_OUTPUT
#define MINIMP3_NO_STDIO
#include "third_party/minimp3/minimp3_ex.h"
#include "codec_vorbis.h"
#define STB_VORBIS_HEADER_ONLY
#include "third_party/stb_vorbis/stb_vorbis.h"

namespace audio {

namespace {

int averageBitrate(uint64_t bytes, int64_t frames, int rate)
{
    return frames > 0 ? int(double(bytes) * 8 * rate / double(frames) / 1000 + 0.5) : 0;
}

class Mp3Decoder final : public Decoder {
public:
    explicit Mp3Decoder(std::unique_ptr<Source> in) : in_(std::move(in)) {}
    ~Mp3Decoder() override { if (open_) mp3dec_ex_close(&mp3_); }
    bool open(std::string* error)
    {
        io_ = {[](void* p, size_t n, void* self) { return static_cast<Source*>(self)->read(p, n); },
               in_.get(),
               [](uint64_t at, void* self) { return static_cast<Source*>(self)->seek(at) ? 0 : -1; },
               in_.get()};
        uint64_t tag = readId3v2(*in_, 0, &tags_);
        readId3v1(*in_, &tags_);
        int err = mp3dec_ex_open_cb(&mp3_, &io_, MP3D_SEEK_TO_SAMPLE);
        open_ = !err;
        if (err || !mp3_.samples || mp3_.info.channels < 1 || mp3_.info.channels > 2 ||
            mp3_.info.hz < 1) {
            if (error) *error = "The file contains no playable sound";
            return false;
        }
        info_.format = mp3_.info.layer == 3 ? "MP3" : mp3_.info.layer == 2 ? "MP2" : "MP1";
        const char* version = mp3_.info.hz >= 32000 ? "MPEG-1" : mp3_.info.hz >= 16000 ? "MPEG-2"
                                                                               : "MPEG-2.5";
        info_.codec = std::string(version) + (mp3_.info.layer == 3 ? " Layer III"
                                              : mp3_.info.layer == 2 ? " Layer II" : " Layer I");
        info_.rate = mp3_.info.hz;
        info_.channels = info_.sourceChannels = mp3_.info.channels;
        info_.frames = int64_t(mp3_.samples / uint64_t(info_.channels));
        info_.bitrate = averageBitrate(in_->size() - std::min(tag, in_->size()), info_.frames,
                                       info_.rate);
        return true;
    }

private:
    size_t decode(float* out, size_t frames) override
    {
        size_t channels = size_t(info_.channels);
        return mp3dec_ex_read(&mp3_, out, frames * channels) / channels;
    }
    bool seekTo(int64_t frame) override
    {
        return !mp3dec_ex_seek(&mp3_, uint64_t(frame) * uint64_t(info_.channels));
    }
    std::unique_ptr<Source> in_;
    mp3dec_io_t io_ = {};
    mp3dec_ex_t mp3_;
    bool open_ = false;
};

class FlacDecoder final : public Decoder {
public:
    explicit FlacDecoder(std::unique_ptr<Source> in) : in_(std::move(in)) {}
    ~FlacDecoder() override { if (flac_) drflac_close(flac_); }
    bool open(bool ogg, std::string* error)
    {
        in_->seek(0);
        flac_ = drflac_open_with_metadata(
            [](void* self, void* p, size_t n) { return of(self).read(p, n); },
            [](void* self, int offset, drflac_seek_origin origin) -> drflac_bool32 {
                Source& in = of(self);
                int64_t base = origin == DRFLAC_SEEK_SET ? 0
                             : origin == DRFLAC_SEEK_CUR ? int64_t(in.tell()) : int64_t(in.size());
                return base + offset >= 0 && in.seek(uint64_t(base + offset));
            },
            [](void* self, drflac_int64* at) -> drflac_bool32 {
                *at = int64_t(of(self).tell());
                return 1;
            },
            onMeta, this, nullptr);
        if (!flac_ || !flac_->channels || flac_->channels > 8 || !flac_->sampleRate) {
            if (error) *error = "The FLAC file is damaged";
            return false;
        }
        info_.format = ogg ? "Ogg FLAC" : "FLAC";
        info_.codec = "FLAC";
        info_.rate = int(flac_->sampleRate);
        info_.sourceChannels = flac_->channels;
        info_.channels = std::min(info_.sourceChannels, 2);
        info_.bits = flac_->bitsPerSample;
        if (flac_->totalPCMFrameCount) info_.frames = int64_t(flac_->totalPCMFrameCount);
        info_.bitrate = averageBitrate(in_->size(), info_.frames, info_.rate);
        return true;
    }

private:
    static Source& of(void* self) { return *static_cast<FlacDecoder*>(self)->in_; }
    static void onMeta(void* self, drflac_metadata* m)
    {
        Tags* tags = &static_cast<FlacDecoder*>(self)->tags_;
        if (m->type == DRFLAC_METADATA_BLOCK_TYPE_VORBIS_COMMENT) {
            drflac_vorbis_comment_iterator it;
            drflac_init_vorbis_comment_iterator(&it, m->data.vorbis_comment.commentCount,
                                                m->data.vorbis_comment.pComments);
            drflac_uint32 length = 0;
            while (const char* c = drflac_next_vorbis_comment(&it, &length))
                addVorbisComment(std::string_view(c, length), tags);
        } else if (m->type == DRFLAC_METADATA_BLOCK_TYPE_PICTURE && m->data.picture.pPictureData) {
            auto& p = m->data.picture;
            addPicture(int(p.type), {p.mime, p.mimeLength},
                       {reinterpret_cast<const char*>(p.pPictureData), p.pictureDataSize}, tags);
        }
    }
    size_t decode(float* out, size_t frames) override
    {
        return size_t(drflac_read_pcm_frames_f32(flac_, frames, out));
    }
    bool seekTo(int64_t frame) override
    {
        return drflac_seek_to_pcm_frame(flac_, drflac_uint64(frame));
    }
    std::unique_ptr<Source> in_;
    drflac* flac_ = nullptr;
};

class VorbisDecoder final : public Decoder {
public:
    explicit VorbisDecoder(std::unique_ptr<Source> in) : in_(std::move(in)) {}
    ~VorbisDecoder() override
    {
        if (vorbis_) stb_vorbis_close(vorbis_);
        free(arena_.alloc_buffer);
    }
    bool open(std::string* error)
    {
        // An arena instead of malloc() and alloca(): a hostile file can neither
        // use up the memory nor a thread's stack.  Untouched pages cost nothing.
        // Comments with a cover picture need up to the size of the file.
        size_t size = (4 << 20) + 2 * size_t(std::min<uint64_t>(in_->size(), 24 << 20));
        arena_.alloc_buffer = static_cast<char*>(malloc(size));
        arena_.alloc_buffer_length_in_bytes = int(size);
        int code = 0;
        if (arena_.alloc_buffer && in_->file()) {
            rewind(in_->file());
            vorbis_ = stb_vorbis_open_file(in_->file(), 0, &code, &arena_);
        } else if (arena_.alloc_buffer && in_->size() <= INT32_MAX) {
            vorbis_ = stb_vorbis_open_memory(in_->data(), int(in_->size()), &code, &arena_);
        }
        stb_vorbis_info vi = {};
        if (vorbis_) vi = stb_vorbis_get_info(vorbis_);
        if (vi.channels < 1 || vi.channels > STB_VORBIS_MAX_CHANNELS || !vi.sample_rate ||
            vi.sample_rate > 1u << 30) {
            if (error) *error = "The Ogg file contains no playable Vorbis sound";
            return false;
        }
        stb_vorbis_comment comments = stb_vorbis_get_comment(vorbis_);
        for (int i = 0; i < comments.comment_list_length; i++)
            if (const char* c = comments.comment_list[i]) addVorbisComment(c, &tags_);
        info_.format = "Ogg Vorbis";
        info_.codec = "Vorbis";
        info_.rate = int(vi.sample_rate);
        info_.sourceChannels = vi.channels;
        info_.channels = std::min(vi.channels, 2);
        int64_t frames = stb_vorbis_stream_length_in_samples64(vorbis_);
        if (frames > 0) info_.frames = frames;
        info_.bitrate = averageBitrate(in_->size(), info_.frames, info_.rate);
        vorbisOrder_ = true;
        stb_vorbis_seek_start(vorbis_);
        return true;
    }

private:
    size_t decode(float* out, size_t frames) override
    {
        int channels = info_.sourceChannels;
        size_t done = 0;
        while (done < frames) {
            int want = int(std::min<size_t>(frames - done, 1 << 16));
            int n = stb_vorbis_get_samples_float_interleaved(vorbis_, channels,
                                                             out + done * size_t(channels),
                                                             want * channels);
            if (n <= 0) break;
            done += size_t(n);
        }
        return done;
    }
    bool seekTo(int64_t frame) override
    {
        return frame ? stb_vorbis_seek64(vorbis_, frame) : stb_vorbis_seek_start(vorbis_);
    }
    std::unique_ptr<Source> in_;
    stb_vorbis_alloc arena_ = {};
    stb_vorbis* vorbis_ = nullptr;
};

std::unique_ptr<Decoder> refuse(std::string* error, const char* reason)
{
    if (error) *error = reason;
    return nullptr;
}

std::unique_ptr<Decoder> openSource(std::unique_ptr<Source> in, std::string* error)
{
    uint8_t h[64] = {0};
    in->seek(0);
    size_t n = in->read(h, sizeof(h));
    if (n < 12) return refuse(error, "The file is too short to be a sound file");
    if (!memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) return openWav(std::move(in), error);
    if (!memcmp(h, "FORM", 4) && !memcmp(h + 8, "AIF", 3)) return openAiff(std::move(in), error);
    if (!memcmp(h, "OggS", 4)) {
        const uint8_t* packet = h + 28;     // after a page header with one segment
        if (!memcmp(packet, "\x7f" "FLAC", 5)) {
            auto d = std::make_unique<FlacDecoder>(std::move(in));
            return d->open(true, error) ? std::unique_ptr<Decoder>(std::move(d)) : nullptr;
        }
        if (!memcmp(packet, "OpusHead", 8)) return refuse(error, "Opus sound is not supported");
        auto d = std::make_unique<VorbisDecoder>(std::move(in));
        return d->open(error) ? std::unique_ptr<Decoder>(std::move(d)) : nullptr;
    }
    // FLAC files, too, are sometimes given an ID3 tag.
    Tags tags;
    uint64_t skip = !memcmp(h, "ID3", 3) ? readId3v2(*in, 0, &tags) : 0;
    uint8_t magic[4] = {0};
    if (in->readAt(skip, magic, 4) && !memcmp(magic, "fLaC", 4)) {
        auto d = std::make_unique<FlacDecoder>(std::move(in));
        return d->open(false, error) ? std::unique_ptr<Decoder>(std::move(d)) : nullptr;
    }
    if (!memcmp(h + 4, "ftyp", 4)) return refuse(error, "AAC and MPEG-4 sound are not supported");
    // MP3 has no signature: a sync word, or a tag, and then several valid frames.
    auto d = std::make_unique<Mp3Decoder>(std::move(in));
    if (d->open(nullptr)) return d;
    return refuse(error, "The file is not a supported sound file");
}

// What each channel adds to left and right, as letters: l r = front, c = centre,
// s = both sides, L R = left or right surround, x = low frequency (left out).
const char* const kLayouts[2][9] = {
    {"", "", "", "lrc", "lrLR", "lrcLR", "lrcxLR", "lrcxsLR", "lrcxLRLR"},
    {"", "", "", "lcr", "lrLR", "lcrLR", "lcrLRx", "lcrLRsx", "lcrLRLRx"}};

}  // namespace

Decoder::~Decoder() = default;

std::unique_ptr<Decoder> Decoder::open(const std::string& path, std::string* error)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return refuse(error, strerror(errno));
    setvbuf(f, nullptr, _IOFBF, 32 << 10);
    return openSource(std::make_unique<Source>(f), error);
}

std::unique_ptr<Decoder> Decoder::openMemory(const void* data, size_t size, std::string* error)
{
    if (!data) size = 0;
    return openSource(std::make_unique<Source>(data, size), error);
}

size_t Decoder::read(float* out, size_t frames)
{
    size_t wide = size_t(info_.sourceChannels), done = 0;
    if (wide <= 2) {
        done = frames ? decode(out, frames) : 0;
    } else {
        const char* layout = kLayouts[vorbisOrder_][wide];
        float left[8], right[8], sum = 0;
        for (size_t c = 0; c < wide; c++) {
            char k = layout[c];
            left[c] = k == 'l' ? 1 : k == 'c' || k == 'L' ? 0.70711f : k == 's' ? 0.5f : 0;
            right[c] = k == 'r' ? 1 : k == 'c' || k == 'R' ? 0.70711f : k == 's' ? 0.5f : 0;
            sum += left[c];
        }
        constexpr size_t kChunk = 1024;
        wide_.resize(kChunk * wide);
        while (done < frames) {
            size_t want = std::min(kChunk, frames - done), n = decode(wide_.data(), want);
            for (size_t i = 0; i < n; i++) {
                float l = 0, r = 0;
                for (size_t c = 0; c < wide; c++) {
                    l += wide_[i * wide + c] * left[c];
                    r += wide_[i * wide + c] * right[c];
                }
                *out++ = l / sum, *out++ = r / sum;
            }
            done += n;
            if (n < want) break;
        }
    }
    position_ += int64_t(done);
    return done;
}

size_t Decoder::read(int16_t* out, size_t frames)
{
    float buffer[2048];
    size_t channels = size_t(info_.channels), done = 0;
    while (done < frames) {
        size_t want = std::min(frames - done, 2048 / channels), n = read(buffer, want);
        toInt16(buffer, out + done * channels, n * channels);
        done += n;
        if (n < want) break;
    }
    return done;
}

bool Decoder::seek(int64_t frame)
{
    frame = std::max<int64_t>(frame, 0);
    if (info_.frames >= 0) frame = std::min(frame, info_.frames);
    if (!seekTo(frame)) return false;
    position_ = frame;
    return true;
}

// Not a local static: MiniOS builds without thread-safe initialisation of those.
static const std::vector<Decoder::FormatName> formatList = {
    {"WAV (PCM 8 to 32 bit, float, IMA ADPCM, A-law, u-law)", "wav"},
    {"AIFF, AIFF-C (PCM, float, A-law, u-law)", "aif aiff aifc"},
    {"MP3 (MPEG-1, 2, 2.5; Layer I, II, III)", "mp3 mp2 mp1"},
    {"FLAC (native and Ogg)", "flac oga"},
    {"Ogg Vorbis", "ogg oga"}};
const std::vector<Decoder::FormatName>& Decoder::formats() { return formatList; }

}  // namespace audio
