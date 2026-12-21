#include "wav.h"

#include <audio/dsp.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <strings.h>

#include "tags.h"

namespace audio {

namespace {

enum class Sample { None, U8, S8, S16, S24, S32, F32, F64, ALaw, MuLaw };

int sampleBytes(Sample s)
{
    switch (s) {
    case Sample::S16: return 2;
    case Sample::S24: return 3;
    case Sample::S32: case Sample::F32: return 4;
    case Sample::F64: return 8;
    case Sample::None: return 0;
    default: return 1;
    }
}

float lawSample(Sample kind, uint8_t v)
{
    int s;
    if (kind == Sample::MuLaw) {
        v = uint8_t(~v);
        s = (((v & 15) << 3) + 0x84) << (v >> 4 & 7);
        s = v & 0x80 ? 0x84 - s : s - 0x84;
    } else {
        v ^= 0x55;
        int e = v >> 4 & 7;
        s = (v & 15) << 4;
        s = e ? (s + 0x108) << (e - 1) : s + 8;
        if (!(v & 0x80)) s = -s;
    }
    return float(s) / 32768.0f;
}

void convert(Sample kind, bool big, const uint8_t* p, float* out, size_t n)
{
    auto u32 = [&](const uint8_t* q) { return big ? be32(q) : le32(q); };
    for (size_t i = 0; i < n; i++) {
        switch (kind) {
        case Sample::U8: out[i] = float(int(p[i]) - 128) / 128.0f; break;
        case Sample::S8: out[i] = float(int8_t(p[i])) / 128.0f; break;
        case Sample::S16: {
            const uint8_t* q = p + i * 2;
            out[i] = float(int16_t(big ? be16(q) : le16(q))) / 32768.0f;
            break;
        }
        case Sample::S24: {
            const uint8_t* q = p + i * 3;
            uint32_t v = big ? uint32_t(q[0] << 16 | q[1] << 8 | q[2])
                             : uint32_t(q[2] << 16 | q[1] << 8 | q[0]);
            out[i] = float(int32_t(v << 8)) / 2147483648.0f;
            break;
        }
        case Sample::S32: out[i] = float(int32_t(u32(p + i * 4))) / 2147483648.0f; break;
        case Sample::F32: {
            uint32_t v = u32(p + i * 4);
            memcpy(&out[i], &v, 4);
            break;
        }
        case Sample::F64: {
            const uint8_t* q = p + i * 8;
            uint64_t v = big ? uint64_t(be32(q)) << 32 | be32(q + 4)
                             : uint64_t(le32(q + 4)) << 32 | le32(q);
            double d;
            memcpy(&d, &v, 8);
            // Out of float's range would be undefined behaviour to convert.
            out[i] = std::fabs(d) < 1e30 ? float(d) : 0;
            break;
        }
        default: out[i] = lawSample(kind, p[i]);
        }
    }
}

class PcmDecoder final : public Decoder {
public:
    PcmDecoder(std::unique_ptr<Source> in, Info info, Tags tags, Sample kind, bool big,
               uint64_t start, uint64_t size)
        : in_(std::move(in)), kind_(kind), big_(big), start_(start)
    {
        info_ = std::move(info);
        tags_ = std::move(tags);
        frameBytes_ = size_t(sampleBytes(kind) * info_.sourceChannels);
        info_.frames = int64_t(size / frameBytes_);
        info_.bitrate = int(uint64_t(frameBytes_) * 8 * uint64_t(info_.rate) / 1000);
        in_->seek(start_);
    }

private:
    size_t decode(float* out, size_t frames) override
    {
        frames = size_t(std::min<int64_t>(int64_t(frames), info_.frames - at_));
        uint8_t buffer[8192];
        size_t done = 0, chunk = sizeof(buffer) / frameBytes_;
        size_t channels = size_t(info_.sourceChannels);
        while (done < frames) {
            size_t n = std::min(chunk, frames - done);
            size_t got = in_->read(buffer, n * frameBytes_) / frameBytes_;
            convert(kind_, big_, buffer, out + done * channels, got * channels);
            done += got;
            if (got < n) break;
        }
        at_ += int64_t(done);
        return done;
    }
    bool seekTo(int64_t frame) override
    {
        at_ = frame;
        return in_->seek(start_ + uint64_t(frame) * frameBytes_);
    }

    std::unique_ptr<Source> in_;
    Sample kind_;
    bool big_;
    uint64_t start_;
    size_t frameBytes_;
    int64_t at_ = 0;
};

// IMA ADPCM in WAV: independent blocks, so seeking is exact and cheap.
class ImaDecoder final : public Decoder {
public:
    ImaDecoder(std::unique_ptr<Source> in, Info info, Tags tags, uint64_t start, uint64_t size,
               size_t blockBytes, int64_t declared)
        : in_(std::move(in)), start_(start), block_(blockBytes)
    {
        info_ = std::move(info);
        tags_ = std::move(tags);
        size_t channels = size_t(info_.sourceChannels), group = 4 * channels;
        perBlock_ = (blockBytes - group) / group * 8 + 1;
        // The last block may be shorter.
        uint64_t blocks = size / blockBytes, rest = size % blockBytes;
        info_.frames = int64_t(blocks * perBlock_);
        if (rest > group) info_.frames += int64_t((rest - group) / group * 8 + 1);
        if (declared >= 0 && declared < info_.frames) info_.frames = declared;
        info_.bitrate = int(uint64_t(blockBytes) * 8 * uint64_t(info_.rate) / perBlock_ / 1000);
        samples_.resize(perBlock_ * channels);
    }

private:
    bool load(int64_t block)
    {
        static const int16_t steps[89] = {
            7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55,
            60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
            337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411,
            1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
            5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500,
            20350, 22385, 24623, 27086, 29794, 32767};
        static const int8_t moves[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
        size_t channels = size_t(info_.sourceChannels), group = 4 * channels;
        if (block == loaded_) return true;
        loaded_ = -1;
        if (!in_->seek(start_ + uint64_t(block) * block_.size())) return false;
        size_t got = in_->read(block_.data(), block_.size());
        if (got < group) return false;
        std::fill(samples_.begin(), samples_.end(), int16_t(0));
        for (size_t c = 0; c < channels; c++) {
            const uint8_t* head = &block_[c * 4];
            int value = int16_t(le16(head)), index = std::min<int>(head[2], 88);
            int16_t* out = &samples_[c];
            *out = int16_t(value);
            for (size_t at = group + c * 4; at + 4 <= got; at += group) {
                for (int k = 0; k < 8; k++) {
                    int code = block_[at + size_t(k / 2)] >> (k & 1 ? 4 : 0) & 15;
                    int step = steps[index], diff = step >> 3;
                    if (code & 1) diff += step >> 2;
                    if (code & 2) diff += step >> 1;
                    if (code & 4) diff += step;
                    value = std::clamp(code & 8 ? value - diff : value + diff, -32768, 32767);
                    index = std::clamp(index + moves[code & 7], 0, 88);
                    out += channels;
                    *out = int16_t(value);
                }
            }
        }
        loaded_ = block;
        return true;
    }
    size_t decode(float* out, size_t frames) override
    {
        size_t done = 0, channels = size_t(info_.sourceChannels);
        frames = size_t(std::min<int64_t>(int64_t(frames), info_.frames - at_));
        while (done < frames && load(at_ / int64_t(perBlock_))) {
            size_t offset = size_t(at_ % int64_t(perBlock_));
            size_t n = std::min(frames - done, perBlock_ - offset);
            toFloat(&samples_[offset * channels], out + done * channels, n * channels);
            done += n;
            at_ += int64_t(n);
        }
        return done;
    }
    bool seekTo(int64_t frame) override { at_ = frame; return true; }

    std::unique_ptr<Source> in_;
    uint64_t start_;
    std::vector<uint8_t> block_;
    std::vector<int16_t> samples_;
    size_t perBlock_;
    int64_t at_ = 0, loaded_ = -1;
};

std::unique_ptr<Decoder> refuse(std::string* error, const char* reason)
{
    if (error) *error = reason;
    return nullptr;
}

const char* codecName(Sample s)
{
    return s == Sample::ALaw ? "A-law" : s == Sample::MuLaw ? "u-law"
         : s == Sample::F32 || s == Sample::F64 ? "PCM float" : "PCM";
}

}  // namespace

std::unique_ptr<Decoder> openWav(std::unique_ptr<Source> in, std::string* error)
{
    uint8_t h[40] = {0};
    Info info;
    Tags tags;
    info.format = "WAV";
    uint32_t tag = 0, align = 0, bits = 0;
    uint64_t start = 0, size = 0, at = 12, end = in->size();
    int64_t declared = -1;
    for (int chunks = 0; chunks < 1000 && at + 8 <= end; chunks++) {
        if (!in->readAt(at, h, 8)) break;
        char id[5] = {0};
        memcpy(id, h, 4);
        uint64_t length = le32(h + 4), body = at + 8, there = end - body;
        if (!strcmp(id, "fmt ") && length >= 16 && !tag) {
            size_t n = size_t(std::min<uint64_t>(length, 40));
            memset(h, 0, sizeof(h));
            if (!in->read(h, n)) break;
            tag = le16(h);
            info.sourceChannels = int(le16(h + 2));
            info.rate = int(std::min<uint32_t>(le32(h + 4), 1u << 30));
            align = le16(h + 12), bits = le16(h + 14);
            if (tag == 0xfffe && n >= 26) tag = le16(h + 24);       // extensible
        } else if (!strcmp(id, "fact") && length >= 4) {
            if (in->read(h, 4) == 4) declared = le32(h);
        } else if (!strcmp(id, "data") && !start) {
            // Programs that write to a pipe leave 0 or -1 as the length.
            bool open = length == 0xffffffffu || (!length && at + 8 < end && there > 8);
            start = body;
            size = open ? there : std::min(length, there);
            length = size;
        } else if (!strcmp(id, "LIST") && length >= 4 && length <= 1 << 20) {
            std::string list(size_t(std::min(length, there)), 0);
            list.resize(in->read(list.data(), list.size()));
            for (size_t p = 4; list.size() >= 12 && !memcmp(list.data(), "INFO", 4) &&
                               p + 8 <= list.size();) {
                size_t n = le32(reinterpret_cast<const uint8_t*>(&list[p + 4]));
                if (n > list.size() - p - 8) n = list.size() - p - 8;
                std::string_view key(&list[p], 4), value(list.data() + p + 8, n);
                value = value.substr(0, strnlen(value.data(), value.size()));
                std::string text = legacyText(value);
                if (key == "INAM") tags.title = text;
                else if (key == "IART") tags.artist = text;
                else if (key == "IPRD") tags.album = text;
                else if (key == "ICRD") tags.date = text;
                else if (key == "IGNR") tags.genre = text;
                else if (key == "ICMT") tags.comment = text;
                p += 8 + n + (n & 1);
            }
        } else if (!strcmp(id, "id3 ") || !strcmp(id, "ID3 ")) {
            readId3v2(*in, body, &tags);
        }
        if (length > there) break;
        at = body + length + (length & 1);
    }
    if (!tag) return refuse(error, "The WAV file has no format description");
    if (!start) return refuse(error, "The WAV file contains no sound");
    if (info.sourceChannels < 1 || info.sourceChannels > 8)
        return refuse(error, "The number of channels is not supported");
    if (info.rate < 1) return refuse(error, "The WAV file has no sample rate");
    info.bits = int(bits);
    info.channels = std::min(info.sourceChannels, 2);
    if (tag == 0x11) {
        size_t group = 4 * size_t(info.sourceChannels);
        if (bits != 4 || align <= group || align % group)
            return refuse(error, "The ADPCM format is damaged");
        info.codec = "IMA ADPCM";
        return std::make_unique<ImaDecoder>(std::move(in), info, tags, start, size, align,
                                            declared);
    }
    // The container size counts: 20 valid bits are stored in 3 bytes.
    uint32_t bytes = info.sourceChannels ? align / uint32_t(info.sourceChannels) : 0;
    if (!bytes || align % uint32_t(info.sourceChannels)) bytes = (bits + 7) / 8;
    Sample kind = Sample::None;
    if (tag == 1) kind = bytes == 1 ? Sample::U8 : bytes == 2 ? Sample::S16
                       : bytes == 3 ? Sample::S24 : bytes == 4 ? Sample::S32 : Sample::None;
    if (tag == 3) kind = bytes == 4 ? Sample::F32 : bytes == 8 ? Sample::F64 : Sample::None;
    if (tag == 6 && bytes == 1) kind = Sample::ALaw;
    if (tag == 7 && bytes == 1) kind = Sample::MuLaw;
    if (kind == Sample::None) return refuse(error, "The WAV encoding is not supported");
    info.codec = codecName(kind);
    return std::make_unique<PcmDecoder>(std::move(in), info, tags, kind, false, start, size);
}

std::unique_ptr<Decoder> openAiff(std::unique_ptr<Source> in, std::string* error)
{
    uint8_t h[26];
    Info info;
    Tags tags;
    info.format = "AIFF";
    if (!in->readAt(8, h, 4)) return refuse(error, "The file is too short");
    bool compressed = h[3] == 'C', known = false, big = true;
    uint64_t start = 0, size = 0, at = 12, end = in->size();
    uint32_t frames = 0;
    Sample kind = Sample::None;
    for (int chunks = 0; chunks < 1000 && at + 8 <= end; chunks++) {
        if (!in->readAt(at, h, 8)) break;
        char id[5] = {0};
        memcpy(id, h, 4);
        uint64_t length = be32(h + 4), body = at + 8, there = end - body;
        if (!strcmp(id, "COMM") && length >= 18) {
            memset(h, 0, sizeof(h));
            in->read(h, size_t(std::min<uint64_t>(length, 22)));
            info.sourceChannels = int(be16(h));
            frames = be32(h + 2);
            info.bits = int(be16(h + 6));
            // The rate is an 80-bit float.
            int exponent = int(be16(h + 8) & 0x7fff) - 16383 - 31;
            double rate = exponent > -64 && exponent < 0 ? std::ldexp(double(be32(h + 10)), exponent) : 0;
            info.rate = rate >= 1 && rate < 1e9 ? int(rate + 0.5) : 0;
            char type[5] = {0};
            memcpy(type, compressed ? reinterpret_cast<char*>(h + 18) : "NONE", 4);
            int b = info.bits;
            if (!strcmp(type, "sowt")) big = false;
            if (!strcmp(type, "NONE") || !strcmp(type, "twos") || !strcmp(type, "sowt"))
                kind = b < 1 ? Sample::None : b <= 8 ? Sample::S8 : b <= 16 ? Sample::S16
                     : b <= 24 ? Sample::S24 : b <= 32 ? Sample::S32 : Sample::None;
            else if (!strcasecmp(type, "fl32")) kind = Sample::F32;
            else if (!strcasecmp(type, "fl64")) kind = Sample::F64;
            else if (!strcasecmp(type, "alaw")) kind = Sample::ALaw;
            else if (!strcasecmp(type, "ulaw")) kind = Sample::MuLaw;
            known = true;
        } else if (!strcmp(id, "SSND") && length >= 8 && in->read(h, 8) == 8) {
            uint64_t skip = 8 + uint64_t(be32(h));
            uint64_t bytes = std::min(length, there);
            if (skip <= bytes) start = body + skip, size = bytes - skip;
        } else if ((!strcmp(id, "NAME") || !strcmp(id, "AUTH")) && length < 4096) {
            std::string text(size_t(std::min(length, there)), 0);
            text.resize(in->read(text.data(), text.size()));
            text.resize(strnlen(text.data(), text.size()));
            (id[0] == 'N' ? tags.title : tags.artist) = legacyText(text);
        } else if (!strcmp(id, "ID3 ")) {
            readId3v2(*in, body, &tags);
        }
        if (length > there) break;
        at = body + length + (length & 1);
    }
    if (!known) return refuse(error, "The AIFF file has no format description");
    if (!start) return refuse(error, "The AIFF file contains no sound");
    if (info.sourceChannels < 1 || info.sourceChannels > 8 || info.rate < 1)
        return refuse(error, "The AIFF format is not supported");
    if (kind == Sample::None) return refuse(error, "The AIFF encoding is not supported");
    info.channels = std::min(info.sourceChannels, 2);
    info.codec = codecName(kind);
    size = std::min<uint64_t>(size, uint64_t(frames) * uint64_t(sampleBytes(kind) * info.sourceChannels));
    return std::make_unique<PcmDecoder>(std::move(in), info, tags, kind, big, start, size);
}

}  // namespace audio
