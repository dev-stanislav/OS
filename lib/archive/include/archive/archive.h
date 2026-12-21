// Archives: ZIP, TAR (ustar, pax, GNU), .tar.gz and .gz.
//
// Reading treats every byte as hostile: offsets, sizes and names are checked,
// overlapping ZIP entries are refused, output is limited in size and ratio.
// Extraction never leaves the destination directory (see extract()).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace archive {

enum class Format { Unknown, Zip, Tar, TarGz, Gzip };

struct Entry {
    enum Type { File, Directory, Symlink, Hardlink, Special };
    std::string name;           // as stored, UTF-8; directories without the final '/'
    Type type = File;
    uint64_t size = 0;          // unpacked
    uint64_t packed = 0;        // in the archive (TAR: same as size)
    uint32_t mode = 0;          // permission bits; 0 = not stored
    int64_t mtime = 0;          // Unix seconds, 0 = unknown
    std::string link;           // target of links
    uint32_t crc = 0;           // ZIP
    bool encrypted = false;     // cannot be read
    std::string method;         // "deflate", "store", or an unsupported "method 12"
    // How the reader finds the data.
    uint64_t offset = 0;
    uint16_t compression = 0;
};

struct Limits {
    uint64_t maxEntries = 200000;
    uint64_t maxTotal = 16ull << 30;    // unpacked size of everything
    // An archive may not unpack to more than ratio * its size, unless the result
    // is smaller than ratioFree.
    uint64_t maxRatio = 250, ratioFree = 100u << 20;
};

// false = stop.
using Sink = std::function<bool(const void* data, size_t size)>;

class Reader {
public:
    // Reads the table of contents.  nullptr and *error on failure.
    static std::unique_ptr<Reader> open(const std::string& path, std::string* error,
                                        const Limits& limits = {});
    virtual ~Reader() = default;

    Format format() const { return format_; }
    const std::vector<Entry>& entries() const { return entries_; }
    int find(std::string_view name) const;              // last one, -1 = none
    uint64_t totalSize() const { return total_; }
    const std::string& path() const { return path_; }
    // Everything lies in one folder of the archive: its name, otherwise "".
    std::string singleRoot() const;

    // Unpacks one entry and verifies its checksum and size.  In .tar.gz files
    // reading in order is fast, going back starts again from the beginning.
    virtual bool read(size_t index, const Sink& sink, std::string* error) = 0;
    // Into memory; refuses entries larger than limit.
    bool read(size_t index, std::string* out, size_t limit, std::string* error);
    // Unpacks everything without storing it.
    bool test(std::string* error, const std::function<bool(uint64_t done)>& onProgress = {});

protected:
    std::string path_;
    Format format_ = Format::Unknown;
    std::vector<Entry> entries_;
    Limits limits_;
    uint64_t total_ = 0;
};

// By content (first bytes, magic numbers).
Format detect(const std::string& path);
const char* formatName(Format format);                  // "ZIP", "TAR (gzip)"

// "a//b/./c" -> "a/b/c".  false for names that must never be used as a path:
// absolute, "..", control characters, empty, too long.
bool safeName(std::string_view name, std::string* clean, std::string* why = nullptr);
// A link target that cannot leave the directory tree of the link at `name`.
bool safeLink(std::string_view name, std::string_view target);

enum class Conflict { Replace, Skip, KeepBoth, Cancel, Fail };
struct Progress {
    uint64_t bytesDone = 0, bytesTotal = 0;
    uint64_t filesDone = 0, filesTotal = 0;
    std::string current;
};
struct ExtractOptions {
    std::vector<std::string> only;      // names or folders in the archive; empty = all
    std::function<bool(const Progress&)> onProgress;            // false = cancel
    std::function<Conflict(const std::string& existing)> onConflict;    // default Fail
    bool symlinks = true;               // false: refuse archives with links
    bool flat = false;                  // without folders (unzip -j)
    bool keepPartial = false;           // default: remove what was created on failure
    bool checkSpace = true;             // refuse when the volume is too full
};
// Unpacks below `directory` (created when missing).  All names are checked before
// anything is written.  Parents that are symbolic links are refused, special files
// too; set-user-id bits and write access for others are dropped; links are created
// last and only when they stay inside.
bool extract(Reader& reader, const std::string& directory, const ExtractOptions& options,
             std::string* error);

// Writes to a temporary file that replaces `path` in finish(); without finish()
// nothing is left behind.
class Writer {
public:
    static std::unique_ptr<Writer> create(const std::string& path, Format format,
                                          std::string* error, int level = -1);
    virtual ~Writer();

    struct Meta {
        uint32_t mode = 0644;
        int64_t mtime = 0;
    };
    virtual bool addData(const std::string& name, std::string_view data, const Meta& meta) = 0;
    virtual bool addDirectory(const std::string& name, const Meta& meta) = 0;
    virtual bool addSymlink(const std::string& name, const std::string& target,
                            const Meta& meta) = 0;
    virtual bool addFile(const std::string& name, const std::string& source) = 0;
    // A file or a folder with its contents (links stay links, special files are
    // skipped), named `name` in the archive.
    bool addTree(const std::string& source, const std::string& name);
    bool finish(std::string* error);
    const std::string& error() const { return error_; }

    std::function<bool(const Progress&)> onProgress;            // false = cancel
    uint64_t bytesTotal = 0;                                    // for onProgress

protected:
    virtual bool finishArchive() = 0;
    bool put(const void* data, size_t size);                    // to the file
    bool fail(const std::string& what);                         // returns false
    bool failErrno(const std::string& path);
    // Reads `source` in pieces and reports progress.
    bool copyFrom(int fd, const std::string& source, uint64_t expected, const Sink& sink);
    void noteFile(const std::string& name);

    std::string path_, temporary_, error_;
    int fd_ = -1;
    uint64_t offset_ = 0;
    int level_ = -1;
    Progress progress_;
    // The archive itself, so that adding its folder does not pack it into itself.
    uint64_t selfDevice_ = 0, selfInode_ = 0;

private:
    bool walk(const std::string& source, const std::string& name, int depth);
};

}  // namespace archive
