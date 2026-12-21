// TAR reading: ustar, pax and GNU long names, plain or gzip-compressed.
#include "internal.h"

#include <algorithm>

namespace archive {
namespace {

// A forward-only stream over the archive that can start again.
class TarStream {
public:
    bool open(const std::string& path, bool compressed)
    {
        file_.reset(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
        compressed_ = compressed;
        return file_.get() >= 0 && restart();
    }
    bool restart()
    {
        position_ = 0;
        return !compressed_ || gz_.open(file_.get(), file_.size());
    }
    uint64_t position() const { return position_; }
    uint64_t fileSize() const { return file_.size(); }
    ssize_t read(void* buf, size_t size)
    {
        ssize_t n = compressed_ ? gz_.read(buf, size) : file_.readSome(position_, buf, size);
        if (n < 0) error_ = compressed_ ? gz_.error() : strerror(errno);
        else position_ += static_cast<uint64_t>(n);
        return n;
    }
    bool readAll(void* buf, size_t size)
    {
        ssize_t n = read(buf, size);
        if (n >= 0 && static_cast<size_t>(n) < size) error_ = "the file is incomplete";
        return n == static_cast<ssize_t>(size);
    }
    bool seek(uint64_t to)
    {
        if (!compressed_) {
            position_ = to;
            return true;
        }
        if (to < position_ && !restart()) return false;
        uint8_t buf[16384];
        while (position_ < to)
            if (!readAll(buf, static_cast<size_t>(std::min<uint64_t>(sizeof(buf), to - position_))))
                return false;
        return true;
    }
    const std::string& error() const { return error_; }

private:
    File file_;
    GzipStream gz_;
    bool compressed_ = false;
    uint64_t position_ = 0;
    std::string error_;
};

// Octal text, or big-endian binary when the top bit is set (GNU).
bool number(const uint8_t* p, size_t n, int64_t* out)
{
    if (p[0] & 0x80) {
        bool negative = p[0] & 0x40;
        uint64_t v = negative ? ~0ull : 0;
        for (size_t i = 0; i < n; i++) {
            uint8_t b = i || negative ? p[i] : p[i] & 0x7F;
            if ((v >> 55) != (negative ? 0x1FF : 0)) return false;
            v = v << 8 | b;
        }
        *out = static_cast<int64_t>(v);
        return true;
    }
    uint64_t v = 0;
    size_t i = 0;
    while (i < n && p[i] == ' ') i++;
    for (; i < n && p[i] >= '0' && p[i] <= '7'; i++) {
        if (v >> 60) return false;
        v = v << 3 | (p[i] - '0');
    }
    if (i < n && p[i] && p[i] != ' ') return false;
    *out = static_cast<int64_t>(v);
    return true;
}

std::string text(const uint8_t* p, size_t n)
{
    size_t len = 0;
    while (len < n && p[len]) len++;
    return std::string(reinterpret_cast<const char*>(p), len);
}

bool decimal(std::string_view s, int64_t* out)
{
    bool negative = !s.empty() && s[0] == '-';
    uint64_t v = 0;
    size_t i = negative, first = i;
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; i++) {
        if (v > (INT64_MAX - 9) / 10) return false;
        v = v * 10 + static_cast<uint64_t>(s[i] - '0');
    }
    if (i == first || (i < s.size() && s[i] != '.')) return false;     // fractions are cut
    *out = negative ? -static_cast<int64_t>(v) : static_cast<int64_t>(v);
    return true;
}

struct Pending {                // from extension headers, for the next entry
    std::string path, link;
    bool hasPath = false, hasLink = false, hasSize = false, hasTime = false, sparse = false;
    int64_t size = 0, mtime = 0;
};

bool parsePax(const std::string& data, Pending* p)
{
    for (size_t at = 0; at < data.size();) {
        size_t space = data.find(' ', at);
        int64_t length;
        if (space == std::string::npos ||
            !decimal(std::string_view(data).substr(at, space - at), &length) || length < 5 ||
            static_cast<uint64_t>(length) > data.size() - at || data[at + length - 1] != '\n' ||
            space + 1 >= at + length)
            return false;
        std::string_view record = std::string_view(data).substr(
            space + 1, at + static_cast<size_t>(length) - space - 2);
        size_t equals = record.find('=');
        if (equals == std::string_view::npos) return false;
        std::string_view key = record.substr(0, equals), value = record.substr(equals + 1);
        if (key == "path") p->path = value, p->hasPath = true;
        else if (key == "linkpath") p->link = value, p->hasLink = true;
        else if (key == "size") {
            if (!decimal(value, &p->size) || p->size < 0) return false;
            p->hasSize = true;
        } else if (key == "mtime") {
            p->hasTime = decimal(value, &p->mtime);
        } else if (key.substr(0, 10) == "GNU.sparse") {
            p->sparse = true;
        }
        at += static_cast<size_t>(length);
    }
    return true;
}

class TarReader : public Reader {
public:
    bool load(const std::string& path, bool compressed, std::string* error, const Limits& limits)
    {
        path_ = path;
        format_ = compressed ? Format::TarGz : Format::Tar;
        limits_ = limits;
        if (!stream_.open(path, compressed)) return set(error, errnoText(path));
        return scan() || set(error, path + ": " + problem_);
    }
    using Reader::read;
    bool read(size_t index, const Sink& sink, std::string* error) override
    {
        if (index >= entries_.size()) return set(error, "no such entry");
        const Entry& e = entries_[index];
        if (e.type != Entry::File) return set(error, e.name + ": not a file");
        if (!stream_.seek(e.offset)) return set(error, e.name + ": " + stream_.error());
        std::vector<uint8_t> buf(65536);
        for (uint64_t left = e.size; left;) {
            size_t n = static_cast<size_t>(std::min<uint64_t>(left, buf.size()));
            if (!stream_.readAll(buf.data(), n)) return set(error, e.name + ": " + stream_.error());
            left -= n;
            if (!sink(buf.data(), n)) return set(error, "cancelled");
        }
        return true;
    }

private:
    bool bad(const std::string& what) { problem_ = what; return false; }
    bool scan();

    TarStream stream_;
    std::string problem_;
};

bool TarReader::scan()
{
    Pending next;
    uint64_t packedFile = stream_.fileSize();
    for (;;) {
        uint8_t h[512];
        ssize_t got = stream_.read(h, sizeof(h));
        if (got < 0) return bad(stream_.error());
        if (got == 0) break;                    // some programs omit the end marker
        if (got < 512) return bad("the file is incomplete");
        if (std::all_of(h, h + 512, [](uint8_t b) { return !b; })) break;

        int64_t stored, size = 0, mode = 0, mtime = 0;
        uint32_t sum = 8 * ' ';
        int32_t signedSum = 8 * ' ';
        for (int i = 0; i < 512; i++)
            if (i < 148 || i >= 156) sum += h[i], signedSum += static_cast<int8_t>(h[i]);
        if (!number(h + 148, 8, &stored) || (stored != sum && stored != signedSum))
            return bad(entries_.empty() ? "not a TAR archive" : "damaged header");
        if (!number(h + 124, 12, &size) || size < 0) return bad("damaged size");
        if (!number(h + 100, 8, &mode)) mode = 0;
        if (!number(h + 136, 12, &mtime)) mtime = 0;
        char kind = static_cast<char>(h[156]);

        if (kind == 'L' || kind == 'K' || kind == 'x') {
            if (size > 1 << 20) return bad("extension header too large");
            std::string data(static_cast<size_t>(size), '\0');
            if (size && !stream_.readAll(&data[0], data.size())) return bad(stream_.error());
            if (!stream_.seek((stream_.position() + 511) & ~511ull)) return bad(stream_.error());
            if (kind == 'x') {
                if (!parsePax(data, &next)) return bad("damaged extension header");
            } else {
                data.resize(strlen(data.c_str()));
                if (kind == 'L') next.path = data, next.hasPath = true;
                else next.link = data, next.hasLink = true;
            }
            continue;
        }

        Entry e;
        e.name = text(h, 100);
        if (memcmp(h + 257, "ustar\0", 6) == 0 && h[345]) e.name = text(h + 345, 155) + "/" + e.name;
        e.link = text(h + 157, 100);
        e.mode = static_cast<uint32_t>(mode) & 0777;
        e.mtime = mtime;
        e.method = "store";
        if (kind != 'g') {
            if (next.hasPath) e.name = next.path;
            if (next.hasLink) e.link = next.link;
            if (next.hasSize) size = next.size;
            if (next.hasTime) e.mtime = next.mtime;
            if (next.sparse || kind == 'S') return bad(e.name + ": sparse files are not supported");
            next = Pending();
        }
        if (e.name.find('\0') != std::string::npos || e.link.find('\0') != std::string::npos)
            return bad("damaged name");
        bool hasData = true;
        switch (kind) {
        case '0': case '\0': case '7': e.type = Entry::File; break;
        case '1': e.type = Entry::Hardlink; break;
        case '2': e.type = Entry::Symlink; hasData = false; break;
        case '5': e.type = Entry::Directory; hasData = false; break;
        case '3': case '4': case '6': e.type = Entry::Special; hasData = false; break;
        default: break;                         // 'g', volume labels...: skipped
        }
        if (!hasData) size = 0;
        if (e.type == Entry::File && !e.name.empty() && e.name.back() == '/') {
            e.type = Entry::Directory;
        }
        while (e.name.size() > 1 && e.name.back() == '/') e.name.pop_back();
        e.offset = stream_.position();
        uint64_t length = static_cast<uint64_t>(size);
        if (length > limits_.maxTotal || total_ > limits_.maxTotal - length)
            return bad("unpacks to more than the allowed size");
        if (e.type == Entry::File) e.size = e.packed = length;
        total_ += length;
        if (total_ > limits_.ratioFree && total_ / (packedFile + 1) > limits_.maxRatio)
            return bad("unpacks to an unreasonable size");
        if (format_ == Format::Tar && length > packedFile - std::min(packedFile, e.offset))
            return bad("the file is incomplete");
        if (strchr("01234567", kind)) {         // includes '\0'
            if (e.name.empty()) return bad("entry without a name");
            if (entries_.size() >= limits_.maxEntries) return bad("too many entries");
            entries_.push_back(std::move(e));
        }
        // The last entry may lack its padding.
        uint64_t end = stream_.position() + length, padded = (end + 511) & ~511ull;
        if (!stream_.seek(end)) return bad(stream_.error());
        uint8_t padding[512];
        if (padded > end && stream_.read(padding, static_cast<size_t>(padded - end)) < 0)
            return bad(stream_.error());
    }
    // Read to the very end: that verifies the gzip checksum of everything.
    if (format_ == Format::TarGz) {
        std::vector<uint8_t> rest(65536);
        for (uint64_t behind = 0;;) {
            ssize_t n = stream_.read(rest.data(), rest.size());
            if (n < 0) return bad(stream_.error());
            if (!n) break;
            if ((behind += static_cast<uint64_t>(n)) > limits_.ratioFree)
                return bad("unpacks to an unreasonable size");
        }
    }
    return true;
}

}  // namespace

std::unique_ptr<Reader> openTar(const std::string& path, bool compressed, std::string* error,
                                const Limits& limits)
{
    std::unique_ptr<TarReader> r(new TarReader);
    if (!r->load(path, compressed, error, limits)) return nullptr;
    return r;
}

}  // namespace archive
