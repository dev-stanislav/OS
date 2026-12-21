// Extraction into a directory.
//
// Order: check every name, then folders and files, then links, then folder modes.
// Each parent below the destination is checked with lstat() to be a real directory
// just before it is used, and files are created with O_EXCL | O_NOFOLLOW, so
// neither the archive nor links that exist already can redirect a write.
#include "internal.h"

#include <algorithm>
#include <cstdio>
#include <unordered_map>

#include <sys/statvfs.h>

namespace archive {
namespace {

struct Item {
    size_t index;
    std::string name;           // clean, relative
};

class Extractor {
public:
    Extractor(Reader& reader, const std::string& directory, const ExtractOptions& options)
        : reader_(reader), options_(options), root_(directory) {}
    bool run();
    void undo();                // removes everything that was created
    std::string error;

private:
    bool plan();
    bool selected(const std::string& name) const;
    bool makeParents(const std::string& name);
    bool makeDirectory(const std::string& name);
    // Decides about something that exists: 1 = write to *path, 2 = replace it,
    // 0 = skip, -1 = stop.
    int resolve(std::string* path);
    bool writeFile(const Item& item);
    bool writeLink(const Item& item);
    bool hardLink(const Item& item);
    bool report(const std::string& name);
    bool stop(const std::string& text) { error = text; return false; }
    static std::string freeName(const std::string& path);

    Reader& reader_;
    const ExtractOptions& options_;
    std::string root_;
    std::string checkedParent_;         // "": the destination itself
    std::vector<Item> items_;
    std::unordered_map<std::string, std::string> written_;      // name -> path on disk
    struct Folder { std::string path; uint32_t mode; int64_t mtime; };
    std::vector<Folder> folders_;
    std::vector<std::pair<std::string, bool>> created_;         // path, is directory
    Progress progress_;
};

bool Extractor::selected(const std::string& name) const
{
    if (options_.only.empty()) return true;
    for (const std::string& wanted : options_.only) {
        std::string clean;
        if (!safeName(wanted, &clean)) continue;
        if (name == clean ||
            (name.size() > clean.size() && name[clean.size()] == '/' &&
             name.compare(0, clean.size(), clean) == 0))
            return true;
    }
    return false;
}

bool Extractor::plan()
{
    const std::vector<Entry>& entries = reader_.entries();
    std::unordered_map<std::string, size_t> last;       // name -> position in items_
    std::unordered_map<std::string, bool> parents;      // names used as folders
    for (size_t i = 0; i < entries.size(); i++) {
        const Entry& e = entries[i];
        std::string clean, why;
        if (e.type == Entry::Directory && (e.name == "." || e.name == "./")) continue;
        if (!safeName(e.name, &clean, &why)) return stop("refused, unsafe name: " + why);
        if (!selected(clean)) continue;
        if (e.type == Entry::Special) return stop(clean + ": refused, special file");
        if (e.type == Entry::Symlink || e.type == Entry::Hardlink) {
            std::string target;
            if (!options_.symlinks || options_.flat) return stop(clean + ": refused, link");
            if (e.type == Entry::Symlink ? !safeLink(clean, e.link) : !safeName(e.link, &target))
                return stop(clean + ": refused, link leaves the folder");
        }
        if (e.encrypted) return stop(clean + ": is encrypted");
        if (options_.flat) {
            if (e.type == Entry::Directory) continue;
            clean = clean.substr(clean.rfind('/') + 1);
        }
        auto old = last.find(clean);
        if (old != last.end()) {
            const Entry& before = entries[items_[old->second].index];
            if (e.type == Entry::Directory && before.type == Entry::Directory) continue;
            // An updated TAR archive appends; the last version counts.  In other
            // formats two files of one name are a trick or a mistake.
            if ((reader_.format() != Format::Tar && reader_.format() != Format::TarGz) ||
                e.type == Entry::Directory || before.type == Entry::Directory)
                return stop(clean + ": refused, appears more than once");
            items_[old->second].index = SIZE_MAX;
        }
        last[clean] = items_.size();
        items_.push_back({i, clean});
        for (size_t slash = clean.find('/'); slash != std::string::npos;
             slash = clean.find('/', slash + 1))
            parents[clean.substr(0, slash)] = true;
    }
    items_.erase(std::remove_if(items_.begin(), items_.end(),
                                [](const Item& i) { return i.index == SIZE_MAX; }), items_.end());
    for (const Item& item : items_) {
        const Entry& e = entries[item.index];
        if (e.type != Entry::Directory && parents.count(item.name))
            return stop(item.name + ": refused, is a file and a folder");
        if (e.type == Entry::File) progress_.bytesTotal += e.size;
        progress_.filesTotal += e.type != Entry::Directory;
    }
    if (!options_.only.empty() && items_.empty()) return stop("nothing in the archive matches");
    return true;
}

bool Extractor::makeDirectory(const std::string& name)
{
    std::string path = root_ + "/" + name;
    struct stat st;
    if (lstat(path.c_str(), &st) == 0)
        return S_ISDIR(st.st_mode) || stop(path + ": refused, exists and is not a folder");
    if (mkdir(path.c_str(), 0755) < 0) return stop(errnoText(path));
    created_.push_back({path, true});
    return true;
}

bool Extractor::makeParents(const std::string& name)
{
    size_t end = name.rfind('/');
    std::string parent = end == std::string::npos ? "" : name.substr(0, end);
    if (parent == checkedParent_) return true;          // checked for the previous entry
    for (size_t slash = parent.find('/');; slash = parent.find('/', slash + 1)) {
        std::string step = parent.substr(0, slash);
        if (!step.empty() && !makeDirectory(step)) return false;
        if (slash == std::string::npos) break;
    }
    checkedParent_ = parent;
    return true;
}

std::string Extractor::freeName(const std::string& path)
{
    size_t slash = path.rfind('/') + 1, dot = path.rfind('.');
    if (dot == std::string::npos || dot <= slash) dot = path.size();
    for (int n = 2;; n++) {
        std::string candidate = path.substr(0, dot) + " " + std::to_string(n) + path.substr(dot);
        struct stat st;
        if (lstat(candidate.c_str(), &st) < 0) return candidate;
    }
}

int Extractor::resolve(std::string* path)
{
    struct stat st;
    if (lstat(path->c_str(), &st) < 0) return 1;
    switch (options_.onConflict ? options_.onConflict(*path) : Conflict::Fail) {
    case Conflict::Replace:
        if (S_ISDIR(st.st_mode)) {
            stop(*path + ": a folder is in the way");
            return -1;
        }
        return 2;
    case Conflict::Skip:
        return 0;
    case Conflict::KeepBoth:
        *path = freeName(*path);
        return 1;
    case Conflict::Cancel:
        stop("cancelled");
        return -1;
    default:
        stop(*path + ": exists already");
        return -1;
    }
}

bool Extractor::report(const std::string& name)
{
    progress_.current = name;
    return !options_.onProgress || options_.onProgress(progress_) || stop("cancelled");
}

bool Extractor::writeFile(const Item& item)
{
    const Entry& e = reader_.entries()[item.index];
    std::string path = root_ + "/" + item.name;
    int choice = resolve(&path);
    if (choice < 0) return false;
    if (choice == 0) {
        progress_.bytesDone += e.size;
        return true;
    }
    // The old file stays until the new one is complete.
    std::string target = path;
    if (choice == 2) path = freeName(path + ".new");
    File out(open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (out.get() < 0) return stop(errnoText(path));
    created_.push_back({path, false});
    std::string problem;
    bool ok = reader_.read(item.index, [&](const void* data, size_t size) {
        if (!writeAll(out.get(), data, size)) return stop(errnoText(path));
        progress_.bytesDone += size;
        return report(item.name);
    }, &problem);
    if (!ok) return error.empty() ? stop(problem) : false;
    uint32_t mode = e.mode ? (e.mode & 0755) | 0600 : 0644;
    if (fchmod(out.get(), mode) < 0) return stop(errnoText(path));
    if (e.mtime) {
        struct timespec times[2] = {};
        times[0].tv_sec = times[1].tv_sec = static_cast<time_t>(e.mtime);
        utimensat(AT_FDCWD, path.c_str(), times, 0);    // not worth failing for
    }
    if (choice == 2) {
        if (rename(path.c_str(), target.c_str()) < 0) return stop(errnoText(target));
        created_.pop_back();
    }
    written_[item.name] = target;
    return true;
}

bool Extractor::hardLink(const Item& item)
{
    const Entry& e = reader_.entries()[item.index];
    std::string target, path = root_ + "/" + item.name;
    safeName(e.link, &target);
    auto source = written_.find(target);        // only files from this archive
    struct stat st;
    if (source == written_.end() || lstat(source->second.c_str(), &st) < 0 || !S_ISREG(st.st_mode))
        return stop(item.name + ": linked file is missing in the archive");
    int choice = resolve(&path);
    if (choice <= 0) return choice == 0;
    if (choice == 2 && unlink(path.c_str()) < 0) return stop(errnoText(path));
    if (link(source->second.c_str(), path.c_str()) == 0) {
        created_.push_back({path, false});
        written_[item.name] = path;
        return true;
    }
    File in(open(source->second.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
    File out(open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (in.get() < 0 || out.get() < 0) return stop(errnoText(path));
    created_.push_back({path, false});
    std::vector<char> buf(65536);
    for (uint64_t at = 0;;) {
        ssize_t n = in.readSome(at, buf.data(), buf.size());
        if (n < 0 || !writeAll(out.get(), buf.data(), static_cast<size_t>(n)))
            return stop(errnoText(path));
        if (!n) break;
        at += static_cast<uint64_t>(n);
    }
    fchmod(out.get(), st.st_mode & 0777);
    written_[item.name] = path;
    return true;
}

bool Extractor::writeLink(const Item& item)
{
    const Entry& e = reader_.entries()[item.index];
    std::string path = root_ + "/" + item.name;
    int choice = resolve(&path);
    if (choice <= 0) return choice == 0;
    if (choice == 2 && unlink(path.c_str()) < 0) return stop(errnoText(path));
    if (symlink(e.link.c_str(), path.c_str()) < 0) return stop(errnoText(path));
    created_.push_back({path, false});
    return true;
}

bool Extractor::run()
{
    while (root_.size() > 1 && root_.back() == '/') root_.pop_back();
    if (!plan()) return false;

    struct stat st;
    if (stat(root_.c_str(), &st) < 0) {
        if (mkdir(root_.c_str(), 0755) < 0) return stop(errnoText(root_));
        created_.push_back({root_, true});
    } else if (!S_ISDIR(st.st_mode)) {
        return stop(root_ + ": not a folder");
    }
    struct statvfs fs;
    if (options_.checkSpace && statvfs(root_.c_str(), &fs) == 0 && fs.f_blocks &&
        progress_.bytesTotal / (fs.f_frsize ? fs.f_frsize : 1) >= fs.f_bavail)
        return stop(root_ + ": not enough free space");
    checkedParent_ = "";

    const std::vector<Entry>& entries = reader_.entries();
    for (const Item& item : items_) {
        const Entry& e = entries[item.index];
        if (e.type == Entry::Symlink || e.type == Entry::Hardlink) continue;
        if (!makeParents(item.name)) return false;
        if (e.type == Entry::Directory) {
            size_t before = created_.size();
            if (!makeDirectory(item.name)) return false;
            if (created_.size() > before)
                folders_.push_back({created_.back().first, e.mode ? (e.mode & 0755) | 0700 : 0755,
                                    e.mtime});
            continue;
        }
        if (!report(item.name) || !writeFile(item)) return false;
        progress_.filesDone++;
    }
    for (Entry::Type type : {Entry::Hardlink, Entry::Symlink}) {
        for (const Item& item : items_) {
            if (entries[item.index].type != type) continue;
            checkedParent_ = "";                // links made a moment ago must be seen
            if (!makeParents(item.name) ||
                !(type == Entry::Symlink ? writeLink(item) : hardLink(item)))
                return false;
            progress_.filesDone++;
        }
    }
    for (size_t i = folders_.size(); i--;) {
        const Folder& f = folders_[i];
        if (lstat(f.path.c_str(), &st) < 0 || !S_ISDIR(st.st_mode)) continue;
        chmod(f.path.c_str(), f.mode);
        if (f.mtime) {
            struct timespec times[2] = {};
            times[0].tv_sec = times[1].tv_sec = static_cast<time_t>(f.mtime);
            utimensat(AT_FDCWD, f.path.c_str(), times, 0);
        }
    }
    return report("");
}

void Extractor::undo()
{
    for (size_t i = created_.size(); i--;) {
        if (created_[i].second) rmdir(created_[i].first.c_str());
        else unlink(created_[i].first.c_str());
    }
}

}  // namespace

bool extract(Reader& reader, const std::string& directory, const ExtractOptions& options,
             std::string* error)
{
    if (directory.empty()) return set(error, "no destination");
    Extractor e(reader, directory, options);
    if (e.run()) return true;
    if (!options.keepPartial) e.undo();
    return set(error, e.error);
}

}  // namespace archive
