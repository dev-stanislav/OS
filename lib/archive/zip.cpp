// ZIP reading.  The central directory is the truth; local headers must agree with
// it, and no two entries may share data (this stops nested "zip bombs").
#include "internal.h"

#include <algorithm>

namespace archive {

int64_t unixFromCivil(int y, int m, int d, int h, int min, int s)
{
    y -= m <= 2;
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (era * 146097ll + doe - 719468) * 86400 + h * 3600 + min * 60 + s;
}

namespace {

// Upper half of code page 437, used by names without the UTF-8 flag.
const uint16_t cp437[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF,
    0x00EE, 0x00EC, 0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA,
    0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557,
    0x255D, 0x255C, 0x255B, 0x2510, 0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559,
    0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4,
    0x221E, 0x03C6, 0x03B5, 0x2229, 0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0};

std::string fromCp437(const std::string& s)
{
    std::string out;
    for (unsigned char c : s) {
        uint32_t v = c < 128 ? c : cp437[c - 128];
        if (v < 0x80) {
            out += static_cast<char>(v);
        } else if (v < 0x800) {
            out += static_cast<char>(0xC0 | v >> 6);
            out += static_cast<char>(0x80 | (v & 63));
        } else {
            out += static_cast<char>(0xE0 | v >> 12);
            out += static_cast<char>(0x80 | (v >> 6 & 63));
            out += static_cast<char>(0x80 | (v & 63));
        }
    }
    return out;
}

class ZipReader : public Reader {
public:
    bool load(const std::string& path, std::string* error, const Limits& limits);
    using Reader::read;
    bool read(size_t index, const Sink& sink, std::string* error) override;

private:
    struct Raw {
        std::string name;       // bytes as stored
        uint64_t end = 0;       // where the next entry (or the directory) starts
    };
    bool findDirectory(uint64_t* start, uint64_t* size, uint64_t* count, uint64_t* shift);
    bool bad(const std::string& what) { problem_ = what; return false; }
    bool parse(const uint8_t* p, size_t left, uint64_t shift, uint64_t start, size_t* used);

    File file_;
    std::vector<Raw> raw_;
    std::string problem_;
};

bool ZipReader::findDirectory(uint64_t* start, uint64_t* size, uint64_t* count, uint64_t* shift)
{
    uint64_t length = file_.size();
    if (length < 22) return bad("not a ZIP archive");
    size_t tail = static_cast<size_t>(std::min<uint64_t>(length, 65535 + 22));
    std::vector<uint8_t> buf(tail);
    if (!file_.readAt(length - tail, buf.data(), tail)) return bad("cannot be read");
    // The last record whose comment ends exactly with the file; otherwise the last one
    // that fits (some programs append a few bytes).
    int found = -1;
    for (int i = static_cast<int>(tail) - 22; i >= 0; i--) {
        if (le32(&buf[i]) != 0x06054B50) continue;
        size_t end = static_cast<size_t>(i) + 22 + le16(&buf[i + 20]);
        if (end == tail) { found = i; break; }
        if (end < tail && found < 0) found = i;
    }
    if (found < 0) return bad("not a ZIP archive, or incomplete");
    const uint8_t* e = &buf[found];
    uint64_t at = length - tail + static_cast<uint64_t>(found), end = at;
    if (le16(e + 4) != le16(e + 6)) return bad("archives in several parts are not supported");
    *count = le16(e + 10);
    *size = le32(e + 12);
    *start = le32(e + 16);
    uint8_t locator[20], big[56];
    if ((*count == 0xFFFF || *size == 0xFFFFFFFF || *start == 0xFFFFFFFF) && at >= 20 &&
        file_.readAt(at - 20, locator, 20) && le32(locator) == 0x07064B50) {
        uint64_t where = le64(locator + 8);
        if (where > at - 20 || at - 20 - where < 56 || !file_.readAt(where, big, 56) ||
            le32(big) != 0x06064B50)
            return bad("damaged ZIP64 directory");
        if (le32(big + 16) || le32(big + 20))
            return bad("archives in several parts are not supported");
        *count = le64(big + 32);
        *size = le64(big + 40);
        *start = le64(big + 48);
        end = where;
    }
    if (*size > end || *start > end - *size) return bad("damaged directory");
    *shift = end - *size - *start;      // something was put in front of the archive
    *start += *shift;
    return true;
}

bool ZipReader::parse(const uint8_t* p, size_t left, uint64_t shift, uint64_t start, size_t* used)
{
    if (left < 46 || le32(p) != 0x02014B50) return bad("damaged directory");
    size_t nameSize = le16(p + 28), extraSize = le16(p + 30), commentSize = le16(p + 32);
    *used = 46 + nameSize + extraSize + commentSize;
    if (*used > left) return bad("damaged directory");
    Entry e;
    Raw raw;
    unsigned host = p[5], flags = le16(p + 8), time = le16(p + 12), date = le16(p + 14);
    uint32_t attributes = le32(p + 38);
    raw.name.assign(reinterpret_cast<const char*>(p + 46), nameSize);
    e.compression = static_cast<uint16_t>(le16(p + 10));
    e.encrypted = flags & 1;
    e.crc = le32(p + 16);
    e.packed = le32(p + 20);
    e.size = le32(p + 24);
    e.offset = le32(p + 42);
    if (date) {
        int month = date >> 5 & 15, day = date & 31;
        if (month >= 1 && month <= 12 && day >= 1)
            e.mtime = unixFromCivil((date >> 9) + 1980, month, day, time >> 11, time >> 5 & 63,
                                    (time & 31) * 2);
    }
    const uint8_t* extra = p + 46 + nameSize;
    for (size_t at = 0; at + 4 <= extraSize;) {
        unsigned id = le16(extra + at), n = le16(extra + at + 2);
        const uint8_t *d = extra + at + 4, *stop = d + n;
        at += 4 + n;
        if (at > extraSize) break;
        if (id == 1) {
            for (uint64_t* field : {&e.size, &e.packed, &e.offset}) {
                if (*field != 0xFFFFFFFF) continue;
                if (stop - d < 8) return bad("damaged ZIP64 entry");
                *field = le64(d);
                d += 8;
            }
        } else if (id == 0x5455 && n >= 5 && (d[0] & 1)) {
            e.mtime = static_cast<int32_t>(le32(d + 1));
        }
    }

    bool utf8 = (flags & 0x800) || validUtf8(raw.name);
    e.name = utf8 ? raw.name : fromCp437(raw.name);
    // Old Windows programs write backslashes although the format forbids it.
    if (host == 0 && e.name.find('/') == std::string::npos)
        std::replace(e.name.begin(), e.name.end(), '\\', '/');
    if (e.name.empty()) return bad("entry without a name");
    if (e.name.find('\0') != std::string::npos) return bad("damaged name");
    if (host == 3 || host == 19) {
        uint32_t type = attributes >> 16 & S_IFMT;
        e.mode = attributes >> 16 & 0777;
        if (type == S_IFLNK) e.type = Entry::Symlink;
        else if (type == S_IFDIR) e.type = Entry::Directory;
        else if (type && type != S_IFREG) e.type = Entry::Special;
    } else if (attributes & 0x10) {
        e.type = Entry::Directory;
    }
    if (e.name.back() == '/') {
        e.type = Entry::Directory;
        while (e.name.size() > 1 && e.name.back() == '/') e.name.pop_back();
    }
    if (e.compression == 0) {
        e.method = "store";
        if (e.packed != e.size && !e.encrypted) return bad(e.name + ": contradictory sizes");
    } else {
        e.method = e.compression == 8 ? "deflate" : "method " + std::to_string(e.compression);
    }
    if (e.type == Entry::Directory && e.size) return bad(e.name + ": folder with contents");
    if (e.offset > start || shift > start - e.offset) return bad(e.name + ": damaged offset");
    e.offset += shift;
    if (start - e.offset < 30 + nameSize || e.packed > start - e.offset - 30 - nameSize)
        return bad(e.name + ": damaged size");
    if (e.size > limits_.maxTotal || total_ > limits_.maxTotal - e.size)
        return bad("unpacks to more than the allowed size");
    if (e.type == Entry::File) total_ += e.size;
    entries_.push_back(std::move(e));
    raw_.push_back(std::move(raw));
    return true;
}

bool ZipReader::load(const std::string& path, std::string* error, const Limits& limits)
{
    path_ = path;
    format_ = Format::Zip;
    limits_ = limits;
    file_.reset(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (file_.get() < 0) return set(error, errnoText(path));
    uint64_t start, size, count, shift;
    if (!findDirectory(&start, &size, &count, &shift)) return set(error, path + ": " + problem_);
    if (count > limits.maxEntries) return set(error, path + ": too many entries");
    if (count > size / 46 || size > 512u << 20) return set(error, path + ": damaged directory");
    std::vector<uint8_t> directory(static_cast<size_t>(size));
    if (!file_.readAt(start, directory.data(), directory.size()))
        return set(error, path + ": cannot be read");
    size_t at = 0;
    for (uint64_t i = 0; i < count; i++) {
        size_t used = 0;
        if (!parse(directory.data() + at, directory.size() - at, shift, start, &used))
            return set(error, path + ": " + problem_);
        at += used;
    }
    if (total_ > limits.ratioFree && total_ / (file_.size() + 1) > limits.maxRatio)
        return set(error, path + ": unpacks to an unreasonable size");

    std::vector<uint32_t> order(entries_.size());
    for (size_t i = 0; i < order.size(); i++) order[i] = static_cast<uint32_t>(i);
    std::sort(order.begin(), order.end(),
              [&](uint32_t a, uint32_t b) { return entries_[a].offset < entries_[b].offset; });
    for (size_t i = 0; i < order.size(); i++) {
        const Entry& e = entries_[order[i]];
        uint64_t end = i + 1 < order.size() ? entries_[order[i + 1]].offset : start;
        raw_[order[i]].end = end;
        if (end - e.offset < 30 + raw_[order[i]].name.size() + e.packed)
            return set(error, path + ": entries overlap");
    }
    for (size_t i = 0; i < entries_.size(); i++) {
        Entry& e = entries_[i];
        if (e.type != Entry::Symlink) continue;
        std::string target;
        if (e.encrypted || !Reader::read(i, &target, 1000, nullptr) ||
            target.find('\0') != std::string::npos)
            return set(error, path + ": " + e.name + ": damaged link");
        e.link = target;
    }
    return true;
}

bool ZipReader::read(size_t index, const Sink& sink, std::string* error)
{
    if (index >= entries_.size()) return set(error, "no such entry");
    const Entry& e = entries_[index];
    const Raw& raw = raw_[index];
    if (e.encrypted) return set(error, e.name + ": is encrypted");
    if (e.compression != 0 && e.compression != 8)
        return set(error, e.name + ": unsupported compression (" + e.method + ")");
    std::vector<uint8_t> in(30 + raw.name.size());
    if (!file_.readAt(e.offset, in.data(), in.size()) || le32(in.data()) != 0x04034B50 ||
        le16(&in[26]) != raw.name.size() ||
        memcmp(&in[30], raw.name.data(), raw.name.size()) != 0 || le16(&in[8]) != e.compression)
        return set(error, e.name + ": entry and directory differ");
    uint64_t at = e.offset + in.size() + le16(&in[28]), left = e.packed;
    if (at > raw.end || left > raw.end - at) return set(error, e.name + ": entries overlap");

    in.resize(65536);
    std::vector<uint8_t> out(e.compression ? 65536 : 0);
    std::unique_ptr<arc_inflate, void (*)(arc_inflate*)> inflate(
        e.compression ? arc_inflate_new(ARC_RAW) : nullptr, arc_inflate_free);
    if (e.compression && !inflate) return set(error, "out of memory");
    uint32_t crc = 0;
    uint64_t done = 0;
    bool end = false;
    while (left || (e.compression && !end)) {
        size_t n = static_cast<size_t>(std::min<uint64_t>(left, in.size()));
        if (n && !file_.readAt(at, in.data(), n)) return set(error, e.name + ": cannot be read");
        at += n;
        left -= n;
        if (!e.compression) {
            crc = arc_crc32(crc, in.data(), n);
            done += n;
            if (!sink(in.data(), n)) return set(error, "cancelled");
            continue;
        }
        const uint8_t* src = in.data();
        size_t room = 0;
        while (!end) {
            uint8_t* dst = out.data();
            room = out.size();
            int result = arc_inflate_run(inflate.get(), &src, &n, &dst, &room);
            if (result == ARC_ERROR)
                return set(error, e.name + ": " + arc_inflate_error(inflate.get()));
            size_t got = out.size() - room;
            if (got > e.size - done) return set(error, e.name + ": larger than declared");
            done += got;
            crc = arc_crc32(crc, out.data(), got);
            if (got && !sink(out.data(), got)) return set(error, "cancelled");
            end = result == ARC_END;
            if (room) break;
        }
        if (end && (n || left || arc_inflate_pending(inflate.get())))
            return set(error, e.name + ": data behind the end");
        if (!end && !left) return set(error, e.name + ": incomplete data");
    }
    if (done != e.size) return set(error, e.name + ": size differs from the directory");
    if (crc != e.crc) return set(error, e.name + ": checksum mismatch");
    return true;
}

}  // namespace

std::unique_ptr<Reader> openZip(const std::string& path, std::string* error, const Limits& limits)
{
    std::unique_ptr<ZipReader> r(new ZipReader);
    if (!r->load(path, error, limits)) return nullptr;
    return r;
}

}  // namespace archive
