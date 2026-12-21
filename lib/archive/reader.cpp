// Common parts of reading: detection, names, gzip files.
#include "internal.h"

#include <cstdio>
#include <cstdlib>

namespace archive {

ssize_t File::readSome(uint64_t offset, void* buf, size_t size) const
{
    size_t done = 0;
    while (done < size) {
        ssize_t n = pread(fd_, static_cast<char*>(buf) + done, size - done,
                          static_cast<off_t>(offset + done));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return -1;
        if (n == 0) break;
        done += static_cast<size_t>(n);
    }
    return static_cast<ssize_t>(done);
}
bool File::readAt(uint64_t offset, void* buf, size_t size) const
{
    return readSome(offset, buf, size) == static_cast<ssize_t>(size);
}
uint64_t File::size() const
{
    struct stat st;
    return fstat(fd_, &st) == 0 && st.st_size > 0 ? static_cast<uint64_t>(st.st_size) : 0;
}

bool writeAll(int fd, const void* data, size_t size)
{
    const char* p = static_cast<const char*>(data);
    while (size) {
        ssize_t n = write(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            if (n == 0) errno = ENOSPC;
            return false;
        }
        p += n;
        size -= static_cast<size_t>(n);
    }
    return true;
}

std::string errnoText(const std::string& path)
{
    return path + ": " + strerror(errno);
}

bool validUtf8(std::string_view s)
{
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3
                 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        if (!n || i + n > s.size()) return false;
        uint32_t v = n == 1 ? c : c & (0x7Fu >> n);
        for (size_t k = 1; k < n; k++) {
            unsigned char d = static_cast<unsigned char>(s[i + k]);
            if ((d & 0xC0) != 0x80) return false;
            v = v << 6 | (d & 0x3F);
        }
        if ((n == 3 && (v < 0x800 || (v >= 0xD800 && v < 0xE000))) ||
            (n == 4 && (v < 0x10000 || v > 0x10FFFF)))
            return false;
        i += n;
    }
    return true;
}

const char* formatName(Format format)
{
    switch (format) {
    case Format::Zip: return "ZIP";
    case Format::Tar: return "TAR";
    case Format::TarGz: return "TAR (gzip)";
    case Format::Gzip: return "gzip";
    default: return "unknown";
    }
}

static bool tarHeader(const uint8_t* b)
{
    char field[9] = {};
    memcpy(field, b + 148, 8);
    char* end;
    unsigned long stored = strtoul(field, &end, 8), sum = 8 * ' ';
    if (end == field) return false;
    for (int i = 0; i < 512; i++)
        if (i < 148 || i >= 156) sum += b[i];
    return sum == stored;
}

Format detect(const std::string& path)
{
    File file(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));    // may be a pipe
    uint8_t b[512] = {};
    struct stat st;
    if (file.get() < 0 || fstat(file.get(), &st) < 0 || !S_ISREG(st.st_mode)) return Format::Unknown;
    ssize_t n = file.readSome(0, b, sizeof(b));
    if (n >= 4 && b[0] == 'P' && b[1] == 'K' &&
        ((b[2] == 3 && b[3] == 4) || (b[2] == 5 && b[3] == 6)))
        return Format::Zip;
    if (n >= 18 && b[0] == 0x1F && b[1] == 0x8B && b[2] == 8) {
        GzipStream gz;
        if (gz.open(file.get(), file.size()) && gz.read(b, sizeof(b)) == 512 && tarHeader(b))
            return Format::TarGz;
        return Format::Gzip;
    }
    if (n == 512 && tarHeader(b)) return Format::Tar;
    return Format::Unknown;
}

std::unique_ptr<Reader> Reader::open(const std::string& path, std::string* error,
                                     const Limits& limits)
{
    struct stat st;
    if (stat(path.c_str(), &st) < 0 || access(path.c_str(), R_OK) < 0) {
        set(error, errnoText(path));
        return nullptr;
    }
    if (!S_ISREG(st.st_mode)) {         // opening a pipe would wait for a writer
        set(error, path + ": not a file");
        return nullptr;
    }
    switch (detect(path)) {
    case Format::Zip: return openZip(path, error, limits);
    case Format::Tar: return openTar(path, false, error, limits);
    case Format::TarGz: return openTar(path, true, error, limits);
    case Format::Gzip: return openGzip(path, error, limits);
    default: break;
    }
    // Self-extracting archives and files with something in front are ZIP files, too.
    if (auto zip = openZip(path, nullptr, limits)) return zip;
    set(error, path + ": not a ZIP, TAR or gzip archive");
    return nullptr;
}

int Reader::find(std::string_view name) const
{
    while (name.size() > 1 && name.back() == '/') name.remove_suffix(1);
    for (size_t i = entries_.size(); i--;)
        if (entries_[i].name == name) return static_cast<int>(i);
    return -1;
}

std::string Reader::singleRoot() const
{
    std::string root;
    for (const Entry& e : entries_) {
        std::string clean;
        if (!safeName(e.name, &clean)) {
            if (e.name == "." || e.name == "./") continue;
            return "";
        }
        size_t slash = clean.find('/');
        if (slash == std::string::npos && e.type != Entry::Directory) return "";
        std::string top = clean.substr(0, slash);
        if (root.empty()) root = top;
        else if (root != top) return "";
    }
    return root;
}

bool Reader::read(size_t index, std::string* out, size_t limit, std::string* error)
{
    out->clear();
    if (index >= entries_.size()) return set(error, "no such entry");
    const Entry& e = entries_[index];
    if (e.size > limit) return set(error, e.name + ": too large");
    bool tooLarge = false;
    bool ok = read(index, [&](const void* data, size_t size) {
        if (size > limit - out->size()) {
            tooLarge = true;
            return false;
        }
        out->append(static_cast<const char*>(data), size);
        return true;
    }, error);
    return tooLarge ? set(error, e.name + ": too large") : ok;
}

bool Reader::test(std::string* error, const std::function<bool(uint64_t)>& onProgress)
{
    uint64_t done = 0;
    bool cancelled = false;
    for (size_t i = 0; i < entries_.size(); i++) {
        if (entries_[i].type != Entry::File) continue;
        bool ok = read(i, [&](const void*, size_t size) {
            done += size;
            cancelled = onProgress && !onProgress(done);
            return !cancelled;
        }, error);
        if (cancelled) return set(error, "cancelled");
        if (!ok) return false;
    }
    return true;
}

// --- Names ----------------------------------------------------------------------
bool safeName(std::string_view name, std::string* clean, std::string* why)
{
    clean->clear();
    if (name.empty()) return set(why, "empty name");
    if (name.size() > 1000) return set(why, "name too long");
    if (name[0] == '/') return set(why, "absolute path");
    for (unsigned char c : name)
        if (c < 0x20 || c == 0x7F) return set(why, "control character in name");
    if (!validUtf8(name)) return set(why, "name is not UTF-8");
    for (size_t at = 0; at <= name.size();) {
        size_t slash = name.find('/', at);
        if (slash == std::string_view::npos) slash = name.size();
        std::string_view part = name.substr(at, slash - at);
        at = slash + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") return set(why, "\"..\" in name");
        if (part.size() > 255) return set(why, "name too long");
        if (!clean->empty()) *clean += '/';
        clean->append(part);
    }
    return clean->empty() ? set(why, "empty name") : true;
}

// Leading ".." steps start in a real directory (extract() makes sure of that), so
// they can be counted.  A later ".." could follow another link and is refused.
bool safeLink(std::string_view name, std::string_view target)
{
    if (target.empty() || target[0] == '/' || target.size() > 1000) return false;
    size_t depth = 0;
    for (char c : name) depth += c == '/';
    bool leading = true;
    for (size_t at = 0; at <= target.size();) {
        size_t slash = target.find('/', at);
        if (slash == std::string_view::npos) slash = target.size();
        std::string_view part = target.substr(at, slash - at);
        at = slash + 1;
        for (unsigned char c : part)
            if (c < 0x20 || c == 0x7F) return false;
        if (part == "..") {
            if (!leading || !depth) return false;
            depth--;
        } else if (!part.empty() && part != ".") {
            leading = false;
        }
    }
    return true;
}

// --- gzip -------------------------------------------------------------------------
bool GzipStream::open(int fd, uint64_t size)
{
    fd_ = fd;
    fileSize_ = size;
    offset_ = 0;
    end_ = false;
    first_ = true;
    left_ = 0;
    error_.clear();
    name_.clear();
    arc_inflate_free(inflate_);
    inflate_ = arc_inflate_new(ARC_GZIP);
    if (!inflate_) error_ = "out of memory";
    buffer_.resize(65536);
    return inflate_ != nullptr;
}

bool GzipStream::fill()
{
    if (left_ || offset_ >= fileSize_) return left_ > 0;
    ssize_t n;
    do n = pread(fd_, buffer_.data(), buffer_.size(), static_cast<off_t>(offset_));
    while (n < 0 && errno == EINTR);
    if (n < 0) error_ = strerror(errno);
    if (n <= 0) return false;
    offset_ += static_cast<uint64_t>(n);
    in_ = buffer_.data();
    left_ = static_cast<size_t>(n);
    return true;
}

ssize_t GzipStream::read(void* buf, size_t size)
{
    uint8_t* out = static_cast<uint8_t*>(buf);
    size_t room = size;
    while (room && !end_) {
        bool more = fill();
        if (!error_.empty()) return -1;
        size_t before = room;
        int result = arc_inflate_run(inflate_, &in_, &left_, &out, &room);
        if (result == ARC_ERROR) {
            error_ = arc_inflate_error(inflate_);
            return -1;
        }
        if (result == ARC_END) {
            if (first_) {
                name_ = arc_inflate_name(inflate_);
                mtime_ = arc_inflate_mtime(inflate_);
                first_ = false;
            }
            // Another member?  Padding and foreign data behind the stream are ignored.
            int next = arc_inflate_peek(inflate_);
            if (next < 0 && fill()) next = in_[0];
            if (!error_.empty()) return -1;
            if (next != 0x1F) end_ = true;
            else arc_inflate_next(inflate_);
        } else if (!more && room == before) {
            error_ = "the file is incomplete";
            return -1;
        }
    }
    return static_cast<ssize_t>(size - room);
}

namespace {
class GzipReader : public Reader {
public:
    bool load(const std::string& path, std::string* error, const Limits& limits)
    {
        path_ = path;
        format_ = Format::Gzip;
        limits_ = limits;
        file_.reset(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
        if (file_.get() < 0) return set(error, errnoText(path));
        // The size is only known after unpacking once (the trailer can lie).
        Entry e;
        e.packed = file_.size();
        e.method = "deflate";
        uint8_t buf[65536];
        GzipStream gz;
        if (!gz.open(file_.get(), e.packed)) return set(error, path + ": " + gz.error());
        for (;;) {
            ssize_t n = gz.read(buf, sizeof(buf));
            if (n < 0) return set(error, path + ": " + gz.error());
            if (!n) break;
            e.size += static_cast<uint64_t>(n);
            e.crc = arc_crc32(e.crc, buf, static_cast<size_t>(n));
            if (e.size > limits.maxTotal ||
                (e.size > limits.ratioFree && e.size / (e.packed + 1) > limits.maxRatio))
                return set(error, path + ": unpacks to an unreasonable size");
        }
        std::string file = path.substr(path.rfind('/') + 1);
        e.name = gz.name();
        if (e.name.empty() || e.name.find('/') != std::string::npos || !validUtf8(e.name))
            e.name = file.size() > 3 && file.substr(file.size() - 3) == ".gz"
                         ? file.substr(0, file.size() - 3) : file + ".out";
        e.mtime = gz.mtime();
        total_ = e.size;
        entries_.push_back(e);
        return true;
    }
    using Reader::read;
    bool read(size_t index, const Sink& sink, std::string* error) override
    {
        if (index) return set(error, "no such entry");
        uint8_t buf[65536];
        GzipStream gz;
        uint64_t done = 0;
        if (!gz.open(file_.get(), file_.size())) return set(error, path_ + ": " + gz.error());
        for (;;) {
            ssize_t n = gz.read(buf, sizeof(buf));
            if (n < 0) return set(error, path_ + ": " + gz.error());
            if (!n) break;
            done += static_cast<uint64_t>(n);
            if (done > total_) return set(error, path_ + ": changed while reading");
            if (!sink(buf, static_cast<size_t>(n))) return set(error, "cancelled");
        }
        return true;
    }
private:
    File file_;
};
}  // namespace

std::unique_ptr<Reader> openGzip(const std::string& path, std::string* error, const Limits& limits)
{
    std::unique_ptr<GzipReader> r(new GzipReader);
    if (!r->load(path, error, limits)) return nullptr;
    return r;
}

}  // namespace archive
