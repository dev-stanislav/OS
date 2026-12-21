// Creating ZIP, TAR and gzip files.
#include "internal.h"

#include <algorithm>
#include <cstdio>
#include <ctime>

#include <dirent.h>

namespace archive {

Writer::~Writer()
{
    if (fd_ >= 0) close(fd_);
    if (!temporary_.empty()) unlink(temporary_.c_str());
}

std::unique_ptr<Writer> Writer::create(const std::string& path, Format format, std::string* error,
                                       int level)
{
    std::unique_ptr<Writer> w;
    if (format == Format::Zip) w = newZipWriter();
    else if (format == Format::Tar || format == Format::TarGz) w = newTarWriter(format == Format::TarGz);
    else {
        set(error, "cannot create this kind of archive");
        return nullptr;
    }
    w->path_ = path;
    w->level_ = level;
    for (int i = 0; w->fd_ < 0 && i < 100; i++) {
        w->temporary_ = path + ".part" + std::to_string(getpid()) + (i ? "-" + std::to_string(i) : "");
        w->fd_ = open(w->temporary_.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (w->fd_ < 0 && errno != EEXIST) break;
    }
    struct stat st;
    if (w->fd_ < 0 || fstat(w->fd_, &st) < 0) {
        set(error, errnoText(path));
        if (w->fd_ < 0) w->temporary_.clear();
        return nullptr;
    }
    w->selfDevice_ = st.st_dev;
    w->selfInode_ = st.st_ino;
    return w;
}

bool Writer::fail(const std::string& what)
{
    if (error_.empty()) error_ = what;
    return false;
}
bool Writer::failErrno(const std::string& path) { return fail(errnoText(path)); }

bool Writer::put(const void* data, size_t size)
{
    if (!writeAll(fd_, data, size)) return failErrno(path_);
    offset_ += size;
    return true;
}

void Writer::noteFile(const std::string& name)
{
    progress_.current = name;
    progress_.bytesTotal = bytesTotal;
    progress_.filesDone++;
}

bool Writer::copyFrom(int fd, const std::string& source, uint64_t expected, const Sink& sink)
{
    std::vector<char> buf(65536);
    for (;;) {
        ssize_t n = ::read(fd, buf.data(), buf.size());
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return failErrno(source);
        if (n == 0) break;
        if (static_cast<uint64_t>(n) > expected) return fail(source + ": changed while reading");
        expected -= static_cast<uint64_t>(n);
        if (!sink(buf.data(), static_cast<size_t>(n))) return false;
        progress_.bytesDone += static_cast<uint64_t>(n);
        if (onProgress && !onProgress(progress_)) return fail("cancelled");
    }
    return expected ? fail(source + ": changed while reading") : true;
}

bool Writer::addTree(const std::string& source, const std::string& name)
{
    return walk(source, name, 0);
}

bool Writer::walk(const std::string& source, const std::string& name, int depth)
{
    struct stat st;
    if (depth > 64) return fail(source + ": too many nested folders");
    if (lstat(source.c_str(), &st) < 0) return failErrno(source);
    if (st.st_dev == selfDevice_ && st.st_ino == selfInode_) return true;
    Meta meta{static_cast<uint32_t>(st.st_mode & 0777), static_cast<int64_t>(st.st_mtime)};
    if (S_ISLNK(st.st_mode)) {
        char target[1025];
        ssize_t n = readlink(source.c_str(), target, sizeof(target) - 1);
        if (n < 0) return failErrno(source);
        return addSymlink(name, std::string(target, static_cast<size_t>(n)), meta);
    }
    if (S_ISREG(st.st_mode)) return addFile(name, source);
    if (!S_ISDIR(st.st_mode)) return true;
    if (!name.empty() && !addDirectory(name, meta)) return false;
    DIR* dir = opendir(source.c_str());
    if (!dir) return failErrno(source);
    std::vector<std::string> children;
    while (struct dirent* e = readdir(dir)) {
        std::string child = e->d_name;
        if (child != "." && child != "..") children.push_back(child);
    }
    closedir(dir);
    std::sort(children.begin(), children.end());
    for (const std::string& child : children)
        if (!walk(source + "/" + child, name.empty() ? child : name + "/" + child, depth + 1))
            return false;
    return true;
}

bool Writer::finish(std::string* error)
{
    if (error_.empty() && finishArchive()) {
        if (fsync(fd_) < 0) failErrno(path_);
        else if (rename(temporary_.c_str(), path_.c_str()) < 0) failErrno(path_);
        else temporary_.clear();
    }
    close(fd_);
    fd_ = -1;
    return error_.empty() || set(error, error_);
}

namespace {

struct Bytes {
    std::string data;
    Bytes& u16(uint32_t v) { data += static_cast<char>(v); data += static_cast<char>(v >> 8); return *this; }
    Bytes& u32(uint32_t v) { return u16(v).u16(v >> 16); }
    Bytes& raw(const std::string& s) { data += s; return *this; }
};

// --- ZIP ----------------------------------------------------------------------------
class ZipWriter : public Writer {
public:
    bool addData(const std::string& name, std::string_view data, const Meta& meta) override
    {
        return addBytes(name, data, S_IFREG | meta.mode, meta.mtime);
    }
    bool addDirectory(const std::string& name, const Meta& meta) override
    {
        return addBytes(name + "/", "", S_IFDIR | meta.mode, meta.mtime);
    }
    bool addSymlink(const std::string& name, const std::string& target, const Meta& meta) override
    {
        return addBytes(name, target, S_IFLNK | 0777, meta.mtime);
    }
    bool addFile(const std::string& name, const std::string& source) override;

private:
    struct Record {
        std::string name;
        uint32_t mode, time, date, crc, packed, size, offset;
        int64_t mtime;
        uint16_t method;
    };
    bool begin(const std::string& name, uint32_t mode, int64_t mtime, uint64_t size, Record* r);
    bool writeHeader(const Record& r);
    bool addBytes(const std::string& name, std::string_view data, uint32_t mode, int64_t mtime);
    bool finishArchive() override;
    static std::string timeExtra(const Record& r)
    {
        return Bytes().u16(0x5455).u16(5).raw("\1").u32(static_cast<uint32_t>(r.mtime)).data;
    }
    std::vector<Record> records_;
};

bool ZipWriter::begin(const std::string& name, uint32_t mode, int64_t mtime, uint64_t size, Record* r)
{
    std::string clean, why;
    if (!safeName(name, &clean, &why)) return fail(name + ": " + why);
    if (size > 0xFFFFFFF0u || offset_ > 0xFFFFFFF0u || records_.size() >= 65534)
        return fail("too large for a ZIP archive, use .tar.gz");
    if (mtime < 0 || mtime > INT32_MAX) mtime = 0;
    time_t t = static_cast<time_t>(mtime);
    struct tm tm = {};
    gmtime_r(&t, &tm);
    if (tm.tm_year < 80) {
        tm = {};
        tm.tm_year = 80;
        tm.tm_mday = 1;
    }
    *r = {};
    r->name = name;
    r->mode = mode;
    r->mtime = mtime;
    r->time = static_cast<uint32_t>(tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2);
    r->date = static_cast<uint32_t>((tm.tm_year - 80) << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday);
    r->offset = static_cast<uint32_t>(offset_);
    return true;
}

bool ZipWriter::writeHeader(const Record& r)
{
    std::string extra = timeExtra(r);
    Bytes b;
    b.u32(0x04034B50).u16(20).u16(0x800).u16(r.method).u16(r.time).u16(r.date).u32(r.crc)
        .u32(r.packed).u32(r.size).u16(static_cast<uint32_t>(r.name.size()))
        .u16(static_cast<uint32_t>(extra.size())).raw(r.name).raw(extra);
    return put(b.data.data(), b.data.size());
}

bool ZipWriter::addBytes(const std::string& name, std::string_view data, uint32_t mode, int64_t mtime)
{
    Record r;
    uint8_t* packed = nullptr;
    size_t packedSize = 0;
    if (!begin(name, mode, mtime, data.size(), &r)) return false;
    r.crc = arc_crc32(0, data.data(), data.size());
    r.size = r.packed = static_cast<uint32_t>(data.size());
    if (level_ != 0 && data.size() > 16 && (mode & S_IFMT) == S_IFREG) {
        if (!arc_compress(ARC_RAW, level_, data.data(), data.size(), &packed, &packedSize))
            return fail("out of memory");
        if (packedSize < data.size()) {
            r.method = 8;
            r.packed = static_cast<uint32_t>(packedSize);
        }
    }
    bool ok = writeHeader(r) &&
              (r.method ? put(packed, packedSize) : put(data.data(), data.size()));
    free(packed);
    if (ok) records_.push_back(r);
    if (ok && (mode & S_IFMT) == S_IFREG) noteFile(name);
    return ok;
}

bool ZipWriter::addFile(const std::string& name, const std::string& source)
{
    File in(open(source.c_str(), O_RDONLY | O_CLOEXEC));
    struct stat st;
    if (in.get() < 0 || fstat(in.get(), &st) < 0) return failErrno(source);
    if (!S_ISREG(st.st_mode)) return fail(source + ": not a file");
    Record r;
    uint64_t size = static_cast<uint64_t>(st.st_size);
    if (!begin(name, S_IFREG | (st.st_mode & 0777), st.st_mtime, size, &r)) return false;
    r.size = static_cast<uint32_t>(size);
    r.method = level_ != 0 && size > 16 ? 8 : 0;
    r.packed = r.method ? 0 : r.size;
    if (!writeHeader(r)) return false;
    uint64_t start = offset_;
    noteFile(name);
    std::unique_ptr<arc_deflate, void (*)(arc_deflate*)> deflate(
        r.method ? arc_deflate_new(ARC_RAW, level_) : nullptr, arc_deflate_free);
    if (r.method && !deflate) return fail("out of memory");
    std::vector<uint8_t> out(r.method ? 65536 : 0);
    auto pack = [&](const uint8_t* data, size_t n, bool finish) {
        for (int result = ARC_OK; result != ARC_END;) {
            uint8_t* to = out.data();
            size_t room = out.size();
            result = arc_deflate_run(deflate.get(), &data, &n, &to, &room, finish);
            if (room < out.size() && !put(out.data(), out.size() - room)) return false;
            if (!finish && !n && room) break;
        }
        return true;
    };
    bool ok = copyFrom(in.get(), source, size, [&](const void* data, size_t n) {
        r.crc = arc_crc32(r.crc, data, n);
        return r.method ? pack(static_cast<const uint8_t*>(data), n, false) : put(data, n);
    });
    if (!ok || (r.method && !pack(nullptr, 0, true))) return false;
    if (r.method) {
        if (offset_ - start > 0xFFFFFFF0u) return fail("too large for a ZIP archive, use .tar.gz");
        r.packed = static_cast<uint32_t>(offset_ - start);
    }
    // Sizes and checksum are known now: write the header again.
    uint64_t end = offset_;
    if (lseek(fd_, r.offset, SEEK_SET) < 0 || !writeHeader(r) ||
        lseek(fd_, static_cast<off_t>(end), SEEK_SET) < 0)
        return failErrno(path_);
    offset_ = end;
    records_.push_back(r);
    return true;
}

bool ZipWriter::finishArchive()
{
    uint64_t start = offset_;
    for (const Record& r : records_) {
        std::string extra = timeExtra(r);
        Bytes b;
        b.u32(0x02014B50).u16(3 << 8 | 20).u16(20).u16(0x800).u16(r.method).u16(r.time).u16(r.date)
            .u32(r.crc).u32(r.packed).u32(r.size).u16(static_cast<uint32_t>(r.name.size()))
            .u16(static_cast<uint32_t>(extra.size())).u16(0).u16(0).u16(0)
            .u32(r.mode << 16 | (S_ISDIR(r.mode) ? 0x10 : 0)).u32(r.offset).raw(r.name).raw(extra);
        if (!put(b.data.data(), b.data.size())) return false;
    }
    if (offset_ > 0xFFFFFFF0u) return fail("too large for a ZIP archive, use .tar.gz");
    uint32_t count = static_cast<uint32_t>(records_.size());
    Bytes b;
    b.u32(0x06054B50).u16(0).u16(0).u16(count).u16(count).u32(static_cast<uint32_t>(offset_ - start))
        .u32(static_cast<uint32_t>(start)).u16(0);
    return put(b.data.data(), b.data.size());
}

// --- TAR -----------------------------------------------------------------------------
class TarWriter : public Writer {
public:
    explicit TarWriter(bool compressed) : compressed_(compressed) {}
    ~TarWriter() override { arc_deflate_free(deflate_); }
    bool addData(const std::string& name, std::string_view data, const Meta& meta) override
    {
        if (!header(name, '0', data.size(), meta, "")) return false;
        noteFile(name);
        return emit(data.data(), data.size()) && pad(data.size());
    }
    bool addDirectory(const std::string& name, const Meta& meta) override
    {
        return header(name + "/", '5', 0, meta, "");
    }
    bool addSymlink(const std::string& name, const std::string& target, const Meta& meta) override
    {
        return header(name, '2', 0, meta, target);
    }
    bool addFile(const std::string& name, const std::string& source) override
    {
        File in(open(source.c_str(), O_RDONLY | O_CLOEXEC));
        struct stat st;
        if (in.get() < 0 || fstat(in.get(), &st) < 0) return failErrno(source);
        if (!S_ISREG(st.st_mode)) return fail(source + ": not a file");
        uint64_t size = static_cast<uint64_t>(st.st_size);
        Meta meta{static_cast<uint32_t>(st.st_mode & 0777), static_cast<int64_t>(st.st_mtime)};
        if (!header(name, '0', size, meta, "")) return false;
        noteFile(name);
        return copyFrom(in.get(), source, size,
                        [&](const void* data, size_t n) { return emit(data, n); }) && pad(size);
    }

private:
    bool emit(const void* data, size_t size, bool finish = false)
    {
        if (!compressed_) return put(data, size);
        if (!deflate_) {
            deflate_ = arc_deflate_new(ARC_GZIP, level_);
            out_.resize(65536);
            if (!deflate_) return fail("out of memory");
        }
        const uint8_t* in = static_cast<const uint8_t*>(data);
        for (;;) {
            uint8_t* to = out_.data();
            size_t room = out_.size();
            int result = arc_deflate_run(deflate_, &in, &size, &to, &room, finish);
            if (room < out_.size() && !put(out_.data(), out_.size() - room)) return false;
            if (result == ARC_END || (!finish && !size && room)) return true;
        }
    }
    bool pad(uint64_t size)
    {
        static const char zero[512] = {};
        return emit(zero, static_cast<size_t>(-size & 511));
    }
    static void octal(char* field, int digits, uint64_t v)
    {
        for (int i = digits; i--; v >>= 3) field[i] = static_cast<char>('0' + (v & 7));
    }
    bool block(const std::string& name, const std::string& prefix, char kind, uint64_t size,
               const Meta& meta, const std::string& link);
    bool header(const std::string& name, char kind, uint64_t size, const Meta& meta,
                const std::string& link);
    bool finishArchive() override
    {
        std::string end(1024, '\0');
        return emit(end.data(), end.size(), true);
    }

    bool compressed_;
    arc_deflate* deflate_ = nullptr;
    std::vector<uint8_t> out_;
};

bool TarWriter::block(const std::string& name, const std::string& prefix, char kind, uint64_t size,
                      const Meta& meta, const std::string& link)
{
    char h[512] = {};
    memcpy(h, name.data(), std::min<size_t>(name.size(), 100));
    octal(h + 100, 7, meta.mode & 0777);
    octal(h + 108, 7, 0);                       // owner: root
    octal(h + 116, 7, 0);
    octal(h + 124, 11, size);
    octal(h + 136, 11, meta.mtime > 0 ? static_cast<uint64_t>(meta.mtime) : 0);
    memset(h + 148, ' ', 8);
    h[156] = kind;
    memcpy(h + 157, link.data(), std::min<size_t>(link.size(), 100));
    memcpy(h + 257, "ustar\0" "00", 8);
    memcpy(h + 345, prefix.data(), std::min<size_t>(prefix.size(), 155));
    uint32_t sum = 0;
    for (char c : h) sum += static_cast<uint8_t>(c);
    octal(h + 148, 6, sum);
    h[154] = 0;
    return emit(h, sizeof(h));
}

bool TarWriter::header(const std::string& name, char kind, uint64_t size, const Meta& meta,
                       const std::string& link)
{
    std::string clean, why, shortName = name, prefix, pax;
    if (!safeName(name, &clean, &why)) return fail(name + ": " + why);
    auto record = [&](const char* key, const std::string& value) {
        size_t rest = strlen(key) + value.size() + 3, length = rest + 1;
        while (std::to_string(length).size() + rest != length)
            length = std::to_string(length).size() + rest;
        pax += std::to_string(length) + " " + key + "=" + value + "\n";
    };
    if (name.size() > 100) {
        size_t slash = name.find('/', name.size() - 101);
        if (slash != std::string::npos && slash > 0 && slash <= 155 && slash + 1 < name.size()) {
            prefix = name.substr(0, slash);
            shortName = name.substr(slash + 1);
        } else {
            record("path", name);
        }
    }
    if (link.size() > 100) record("linkpath", link);
    if (size >> 33) record("size", std::to_string(size));
    if (!pax.empty() && (!block("PaxHeader", "", 'x', pax.size(), Meta(), "") ||
                         !emit(pax.data(), pax.size()) || !pad(pax.size())))
        return false;
    return block(shortName, prefix, kind, size >> 33 ? 0 : size, meta, link);
}

}  // namespace

std::unique_ptr<Writer> newZipWriter() { return std::unique_ptr<Writer>(new ZipWriter); }
std::unique_ptr<Writer> newTarWriter(bool compressed)
{
    return std::unique_ptr<Writer>(new TarWriter(compressed));
}

}  // namespace archive
