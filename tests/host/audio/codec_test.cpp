// Decoders: exact samples, seeking, metadata, damaged files.
#include <audio/audio.h>

#include <ctime>
#include <memory>

#include "check.h"

using audio::Decoder;

static const std::string kData = "tests/host/audio/data/";

static std::string load(const std::string& name)
{
    std::string s;
    FILE* f = fopen((kData + name).c_str(), "rb");
    CHECK(f, "%s", name.c_str());
    if (!f) exit(1);
    char buffer[4096];
    while (size_t n = fread(buffer, 1, sizeof(buffer), f)) s.append(buffer, n);
    fclose(f);
    return s;
}

static std::vector<float> readAll(Decoder& d, size_t step = 1000)
{
    size_t channels = size_t(d.info().channels);
    std::vector<float> all;
    for (;;) {
        size_t at = all.size();
        all.resize(at + step * channels);
        size_t n = d.read(&all[at], step);
        all.resize(at + n * channels);
        if (n < step) return all;
    }
}

struct File {
    const char *name, *format, *codec;
    int rate, channels, sourceChannels, bits;
    int64_t frames;
    double quality;             // least SNR in dB; 0 = exact
    double seekQuality;         // after seeking against reading from the start; 0 = exact
};
// The lossy numbers are a little below what was measured.
static const File kFiles[] = {
    {"stereo.flac", "FLAC", "FLAC", 44100, 2, 2, 16, 66173, 0, 0},
    {"deep24.flac", "FLAC", "FLAC", 96000, 2, 2, 24, 9601, 0, 0},
    {"surround.flac", "FLAC", "FLAC", 48000, 2, 6, 16, 9600, 90, 0},
    {"stereo.oga", "Ogg FLAC", "FLAC", 44100, 2, 2, 16, 66173, 0, 0},
    {"mono.aiff", "AIFF", "PCM", 22050, 1, 1, 16, 11111, 0, 0},
    {"ima.wav", "WAV", "IMA ADPCM", 44100, 2, 2, 4, 0, 30, 0},
    {"alaw.wav", "WAV", "A-law", 22050, 1, 1, 8, 11111, 35, 0},
    {"mulaw.wav", "WAV", "u-law", 22050, 1, 1, 8, 11111, 35, 0},
    {"cbr.mp3", "MP3", "MPEG-1 Layer III", 44100, 2, 2, 0, 66173, 25, 100},
    {"vbr.mp3", "MP3", "MPEG-1 Layer III", 44100, 2, 2, 0, 66173, 25, 100},
    {"mono22_notag.mp3", "MP3", "MPEG-2 Layer III", 22050, 1, 1, 0, 0, 0, 100},
    {"layer2.mp2", "MP2", "MPEG-1 Layer II", 44100, 2, 2, 0, 0, 0, 100},
    {"stereo.ogg", "Ogg Vorbis", "Vorbis", 44100, 2, 2, 0, 66173, 20, 100},
    {"surround.ogg", "Ogg Vorbis", "Vorbis", 48000, 2, 6, 0, 9600, 20, 100},
};

static std::vector<float> expected(const File& f, size_t frames)
{
    std::vector<float> out;
    double scale = f.bits == 24 ? 8388607 : 32767, full = f.bits == 24 ? 8388608 : 32768;
    for (size_t i = 0; i < frames; i++)
        for (int c = 0; c < f.channels; c++) {
            double t = double(i) / f.rate;
            // Six channels: left, centre and left surround hold the first
            // signal; right and right surround the second.
            double v = floor(signalAt(c, t) * scale + 0.5) / full;
            if (f.sourceChannels == 6) {
                double l = signalAt(0, t), r = signalAt(1, t);
                v = c ? (r + 0.70711 * (l + r)) / 2.41421 : (l + 0.70711 * (l + l)) / 2.41421;
                v *= scale / full;
            }
            out.push_back(float(v));
        }
    return out;
}

TEST(codec_files)
{
    for (auto& f : kFiles) {
        std::string error;
        auto d = Decoder::open(kData + f.name, &error);
        CHECK(d, "%s: %s", f.name, error.c_str());
        if (!d) continue;
        auto& i = d->info();
        CHECK(i.format == f.format, "%s: %s", f.name, i.format.c_str());
        CHECK(i.codec == f.codec, "%s: %s", f.name, i.codec.c_str());
        CHECK(i.rate == f.rate && i.channels == f.channels && i.sourceChannels == f.sourceChannels,
              "%s: %d Hz, %d/%d channels", f.name, i.rate, i.channels, i.sourceChannels);
        CHECK(i.bits == f.bits, "%s: %d bits", f.name, i.bits);
        if (f.frames) CHECK(i.frames == f.frames, "%s: %lld frames", f.name, (long long)i.frames);
        auto got = readAll(*d);
        size_t channels = size_t(f.channels), frames = got.size() / channels;
        CHECK(int64_t(frames) == i.frames, "%s: read %zu of %lld", f.name, frames, (long long)i.frames);
        CHECK(d->position() == int64_t(frames));
        auto want = expected(f, frames);
        double quality = 0;
        if (!strcmp(f.name, "mono22_notag.mp3") || !strcmp(f.name, "layer2.mp2")) {
            // Without a header that says so, the encoder's delay remains.
            size_t best = 0;
            for (size_t delay = 0; delay < 2400; delay++) {
                double q = snr(&got[(4000 + delay) * channels], &want[4000 * channels], 4000 * channels);
                if (q > quality) quality = q, best = delay;
            }
            CHECK(quality > 20, "%s: %.1f dB", f.name, quality);
            printf("     %-18s %6.1f dB, %zu frames encoder delay\n", f.name, quality, best);
        } else {
            quality = snr(got.data(), want.data(), got.size());
            if (f.quality) CHECK(quality > f.quality, "%s: %.1f dB", f.name, quality);
            else CHECK(got == want, "%s: not exact, %.1f dB", f.name, quality);
            printf("     %-18s %6.1f dB%s\n", f.name, quality, got == want ? " (exact)" : "");
        }

        // From memory, in odd pieces: the same samples.
        std::string bytes = load(f.name);
        auto m = Decoder::openMemory(bytes.data(), bytes.size());
        CHECK(m && readAll(*m, 333) == got, "%s from memory", f.name);

        // Seeking, also behind the end and back to the start.
        std::vector<float> part(700 * channels);
        srand(7);
        double worst = 200;
        for (int k = 0; k < 60; k++) {
            int64_t to = k == 0 ? int64_t(frames) - 10 : k == 1 ? 0 : k == 2 ? i.frames + 5
                       : k == 3 ? 1 : rand() % int64_t(frames);
            Decoder& use = k & 1 ? *d : *m;
            CHECK(use.seek(to), "%s: seek %lld", f.name, (long long)to);
            to = std::min(to, i.frames);
            CHECK(use.position() == to);
            size_t n = use.read(part.data(), 700);
            CHECK(n == std::min<size_t>(700, frames - size_t(to)), "%s: %zu after seek to %lld",
                  f.name, n, (long long)to);
            if (n * channels) worst = std::min(worst, snr(part.data(), &got[size_t(to) * channels], n * channels));
        }
        CHECK(f.seekQuality ? worst > f.seekQuality : worst == 200, "%s: seeking %.1f dB", f.name, worst);
    }
}

// The checksum is that of sox' output, see data/make.py.
TEST(codec_ima_like_sox)
{
    auto d = Decoder::open(kData + "ima.wav");
    std::vector<int16_t> all(200000);
    size_t n = d->read(all.data(), 100000) * 2 * 2;
    all.resize(n / 2);
    uint32_t crc = ~0u;
    for (size_t i = 0; i < n; i++) {
        crc ^= uint8_t(uint16_t(all[i / 2]) >> (i & 1 ? 8 : 0));
        for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (crc & 1 ? 0xedb88320u : 0);
    }
    CHECK(n == 66173 * 4 && ~crc == 0x8830b626u, "%zu bytes, crc 0x%08x", n, ~crc);
}

TEST(codec_tags)
{
    for (const char* name : {"stereo.flac", "stereo.oga", "stereo.ogg", "cbr.mp3"}) {
        auto d = Decoder::open(kData + name);
        auto& t = d->tags();
        CHECK(t.title == "Тони", "%s: '%s'", name, t.title.c_str());
        CHECK(t.artist == "MiniOS", "%s: '%s'", name, t.artist.c_str());
        CHECK(t.album == "Tests" && t.track == 7, "%s: '%s' %d", name, t.album.c_str(), t.track);
        if (strcmp(name, "stereo.oga")) {
            CHECK(t.coverType == "image/png" && t.cover.size() > 60 && t.cover.substr(1, 3) == "PNG",
                  "%s: cover %zu '%s'", name, t.cover.size(), t.coverType.c_str());
        }
    }
    CHECK(Decoder::open(kData + "cbr.mp3")->tags().genre == "Ambient");
    CHECK(Decoder::open(kData + "vbr.mp3")->tags().title == "Tones");

    // ID3v1 in the Windows code page of its user, and Latin-1.
    std::string mp3 = load("mono22_notag.mp3"), tag = "TAG";
    tag += "\xc2\xb3\xf2\xe0\xed\xed\xff, \xf1\xe2\xb3\xf2\xe5";    // "Вітання, світе"
    tag.resize(33, 0);
    tag += "Caf\xe9 Ol\xe9";
    tag.resize(128, 0);
    mp3 += tag;
    auto d = Decoder::openMemory(mp3.data(), mp3.size());
    CHECK(d->tags().title == "Вітання, світе", "'%s'", d->tags().title.c_str());
    CHECK(d->tags().artist == "Café Olé", "'%s'", d->tags().artist.c_str());

    // ID3v2.4 with unsynchronisation, a data length and an odd-sized UTF-16 text.
    std::string body("TIT2\0\0\0\x0a\0\x03\0\0\0\x05\x01\xff\0\xfe\x41\0", 20);
    std::string v24 = std::string("ID3\x04\0\0\0\0\0", 9) + char(body.size()) + body + load("mono22_notag.mp3");
    d = Decoder::openMemory(v24.data(), v24.size());
    CHECK(d && d->tags().title == "A", "'%s'", d ? d->tags().title.c_str() : "");
}

static std::string le(uint32_t v, int n)
{
    std::string s;
    for (int i = 0; i < n; i++) s += char(v >> (8 * i));
    return s;
}
static std::string makeWav(int tag, int channels, int bits, const std::string& data,
                           const std::string& before = "", uint32_t length = 0)
{
    int align = channels * bits / 8;
    std::string body = "WAVE" + before + "fmt " + le(16, 4) + le(uint32_t(tag), 2) + le(uint32_t(channels), 2) +
                       le(8000, 4) + le(uint32_t(8000 * align), 4) + le(uint32_t(align), 2) + le(uint32_t(bits), 2) +
                       "data" + le(length ? length : uint32_t(data.size()), 4) + data;
    return "RIFF" + le(uint32_t(body.size()), 4) + body;
}

TEST(codec_wav_formats)
{
    auto decode = [](const std::string& file) {
        std::string error;
        auto d = Decoder::openMemory(file.data(), file.size(), &error);
        CHECK(d, "%s", error.c_str());
        return d ? readAll(*d) : std::vector<float>();
    };
    using V = std::vector<float>;
    CHECK(decode(makeWav(1, 1, 8, std::string("\x00\x80\xc0\xff", 4))) == (V{-1, 0, 0.5f, 127 / 128.f}));
    CHECK(decode(makeWav(1, 2, 16, le(0x8000, 2) + le(0x4000, 2) + le(1, 2) + le(0xffff, 2))) ==
          (V{-1, 0.5f, 1 / 32768.f, -1 / 32768.f}));
    CHECK(decode(makeWav(1, 1, 24, le(0x800000, 3) + le(0x400000, 3) + le(0xffffff, 3))) ==
          (V{-1, 0.5f, -1 / 8388608.f}));
    CHECK(decode(makeWav(1, 1, 32, le(0x80000000, 4) + le(0x40000000, 4))) == (V{-1, 0.5f}));
    CHECK(decode(makeWav(3, 1, 32, le(0x3f000000, 4) + le(0xbf800000, 4))) == (V{0.5f, -1}));
    CHECK(decode(makeWav(3, 1, 64, le(0, 4) + le(0x3fe00000, 4))) == (V{0.5f}));
    // An unknown chunk of odd size, tags, a length that promises too much.
    std::string info = std::string("INFOINAM") + le(5, 4) + std::string("Tone\0\0", 6);
    std::string file = makeWav(1, 1, 16, le(0x4000, 2), "junk" + le(3, 4) + "abc" + std::string(1, 0) +
                                                        "LIST" + le(uint32_t(info.size()), 4) + info, 999);
    CHECK(decode(file) == (V{0.5f}));
    CHECK(Decoder::openMemory(file.data(), file.size())->tags().title == "Tone");
    // Written to a pipe: no length.
    CHECK(decode(makeWav(1, 1, 16, std::string(20, 0), "", 0xffffffff)).size() == 10);
    // Rounding and limits of the 16-bit interface.
    file = makeWav(3, 1, 32, le(0x40000000, 4) + le(0xc0000000, 4) + le(0x7fc00000, 4) + le(0x37800000, 4));
    int16_t s[4];
    CHECK(Decoder::openMemory(file.data(), file.size())->read(s, 4) == 4);
    CHECK(s[0] == 32767 && s[1] == -32768 && s[2] == 0 && s[3] == 0, "%d %d %d %d", s[0], s[1], s[2], s[3]);
}

TEST(codec_refusals)
{
    auto reason = [](const std::string& bytes) {
        std::string error;
        CHECK(!Decoder::openMemory(bytes.data(), bytes.size(), &error));
        return error;
    };
    CHECK(reason("") == "The file is too short to be a sound file");
    CHECK(reason(std::string(100000, 'x')) == "The file is not a supported sound file");
    CHECK(reason("RIFF....WAVE" + std::string(50, 0)).find("format") != std::string::npos);
    CHECK(reason(makeWav(1, 0, 16, "abcd")).find("channels") != std::string::npos);
    CHECK(reason(makeWav(1, 9, 16, std::string(18, 0))).find("channels") != std::string::npos);
    CHECK(reason(makeWav(0x55, 2, 16, "abcd")).find("not supported") != std::string::npos);
    CHECK(reason("OggS" + std::string(24, 0) + "OpusHead" + std::string(99, 0)).find("Opus") == 0);
    std::string error;
    CHECK(!Decoder::open("/nonexistent/file.wav", &error) && error == "No such file or directory");
}

template <class F> struct Finally { F run; ~Finally() { run(); } };
template <class F> Finally(F) -> Finally<F>;

// Damaged files must neither crash nor hang; ASan and UBSan watch.
TEST(codec_fuzz)
{
    const char* count = getenv("AUDIO_FUZZ");
    int rounds = count ? atoi(count) : 60, opened = 0, total = 0;
    double slowest = 0;
    const char* seedText = getenv("AUDIO_FUZZ_SEED");
    uint32_t seed = seedText ? uint32_t(strtoul(seedText, nullptr, 0)) : 12345;
    auto random = [&](uint32_t n) {
        seed = seed * 1664525 + 1013904223;
        return n ? uint32_t((uint64_t(seed) * n) >> 32) : 0;
    };
    std::vector<float> buffer(2 * 4096);
    for (auto& f : kFiles) {
        const std::string original = load(f.name);
        for (int round = 0; round < rounds; round++) {
            std::string s = original;
            uint32_t kind = random(6), size = uint32_t(s.size());
            // Headers are where decoders trust numbers.
            uint32_t area = random(2) ? std::min(size, 600u) : size;
            if (kind == 0) s.resize(random(size));
            if (kind == 1) s.erase(random(size), random(5000));
            if (kind == 2) s.insert(random(size), s.substr(random(size), random(3000)));
            for (uint32_t n = kind < 3 ? random(3) : 1 + random(kind == 5 ? 200 : 6); n && !s.empty(); n--) {
                uint32_t at = random(std::min(area, uint32_t(s.size())));
                static const char special[] = {0, 1, 127, char(128), char(255), 64};
                s[at] = random(3) ? char(random(256)) : special[random(6)];
            }
            // An exact copy on the heap: every read past the end is noticed.
            std::unique_ptr<char[]> copy(new char[s.size() + 1]);
            memcpy(copy.get(), s.data(), s.size());
            if (getenv("AUDIO_FUZZ_KEEP")) {
                FILE* out = fopen(getenv("AUDIO_FUZZ_KEEP"), "wb");
                fwrite(s.data(), 1, s.size(), out);
                fclose(out);
            }
            total++;
            clock_t began = clock();
            Finally time{[&] {
                double seconds = double(clock() - began) / CLOCKS_PER_SEC;
                if (seconds > slowest) slowest = seconds;
                CHECK(seconds < 20, "%s, round %d: %.1f s", f.name, round, seconds);
            }};
            auto d = Decoder::openMemory(copy.get(), s.size());
            if (!d) continue;
            opened++;
            CHECK(d->info().channels >= 1 && d->info().channels <= 2 && d->info().rate > 0);
            int64_t length = d->info().frames;
            for (int k = 0; k < 6; k++) {
                for (int r = 0; r < 12 && d->read(buffer.data(), 1 + random(4096)); r++) {}
                d->seek(int64_t(random(uint32_t(std::min<int64_t>(std::max<int64_t>(length, 1), 1 << 30)) + 10)));
            }
        }
    }
    printf("     %d damaged files, %d still opened, slowest %.2f s\n", total, opened, slowest);
}

int main(int argc, char** argv) { return runTests(argc, argv); }
