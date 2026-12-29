// Recursive copy, move and delete.
//
// The kernel has no openat(), so trees are walked by path.  Every directory and
// file is opened with O_NOFOLLOW and compared with the lstat() that led to it;
// that keeps an operation inside its tree when links are swapped in meanwhile.
#include <base/files.h>
#include <base/strings.h>
#include <base/system.h>

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <memory>

#include "internal.h"

namespace base {
namespace {

using detail::Fd;

constexpr size_t kBuffer = 256 * 1024;

bool sameFile(const struct stat& a, const struct stat& b) { return a.st_dev == b.st_dev && a.st_ino == b.st_ino; }

// The names in a directory that is still the one `expected` describes.
bool readNames(const std::string& path, const struct stat& expected, std::vector<std::string>* names)
{
    Fd fd(open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    struct stat st;
    if (!fd.valid() || fstat(fd.get(), &st) < 0) return false;
    if (!sameFile(st, expected)) {
        errno = ELOOP;
        return false;
    }
    DIR* dir = fdopendir(fd.get());
    if (!dir) return false;
    fd.release();
    for (;;) {
        errno = 0;
        struct dirent* e = readdir(dir);
        if (!e) break;
        if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) names->push_back(e->d_name);
    }
    int error = errno;
    closedir(dir);
    errno = error;
    return !error;
}

// Is `path` the directory `st` or something below it?  Follows the real parents.
bool isInside(const std::string& path, const struct stat& st)
{
    char resolved[PATH_MAX];
    if (!realpath(path.c_str(), resolved)) return false;
    for (std::string p = resolved;; p = pathParent(p)) {
        struct stat here;
        if (stat(p.c_str(), &here) == 0 && sameFile(here, st)) return true;
        if (p == "/") return false;
    }
}

class Runner {
public:
    explicit Runner(FileOperation& op) : op_(op) {}

    void begin()
    {
        op_.error.clear();
        op_.cancelled = false;
    }
    void scan(const std::string& path)
    {
        struct stat st;
        if (!report() || lstat(path.c_str(), &st) < 0) return;
        progress_.filesTotal++;
        if (S_ISREG(st.st_mode)) progress_.bytesTotal += static_cast<uint64_t>(st.st_size);
        std::vector<std::string> names;
        if (S_ISDIR(st.st_mode) && readNames(path, st, &names))
            for (const std::string& name : names) scan(pathJoin(path, name));
    }
    void countOne() { progress_.filesTotal++; }
    bool stopped() const { return op_.cancelled || full_; }

    bool transfer(std::string source, const std::string& directory, std::string name, bool moving)
    {
        failedAt_.clear();
        while (source.size() > 1 && source.back() == '/') source.pop_back();
        if (name.empty()) name = pathName(source);
        const char* what = moving ? tr("“%s” could not be moved. %s.") : tr("“%s” could not be copied. %s.");
        struct stat st, there;
        if (lstat(source.c_str(), &st) < 0) return fail(what, source, errno);
        if (name.empty() || name == "." || name == ".." || name == "/") return fail(what, source, EINVAL);
        if (S_ISDIR(st.st_mode) && isInside(directory, st))
            return failText(format(tr("The folder “%s” cannot be placed into itself."), name.c_str()));

        std::string target = pathJoin(directory, name);
        bool replace = false;
        if (lstat(target.c_str(), &there) == 0) {
            struct stat a, b;
            bool sameFolder = stat(pathParent(source).c_str(), &a) == 0 &&
                              stat(directory.c_str(), &b) == 0 && sameFile(a, b);
            if (sameFolder && sameFile(st, there)) {
                if (moving) return done(source);
                target = pathJoin(directory, uniqueName(directory, name));      // duplicate
            } else {
                switch (op_.onConflict ? op_.onConflict(target) : Conflict::KeepBoth) {
                case Conflict::Cancel: return cancel();
                case Conflict::Skip: return done(source);
                case Conflict::KeepBoth: target = pathJoin(directory, uniqueName(directory, name)); break;
                case Conflict::Replace:
                    if (S_ISDIR(there.st_mode) && isInside(pathParent(source), there))
                        return failText(format(tr("“%s” cannot replace the folder that contains it."), name.c_str()));
                    replace = true;
                }
            }
        }

        if (moving) {
            if (install(source, target, replace)) {
                if (op_.onCommitted) op_.onCommitted(source, target);
                return done(source);
            }
            if (errno != EXDEV) return fail(what, source, errno);
            // Another file system: copy, then delete.  Find out now, not after
            // gigabytes, that the original cannot be deleted.
            if (access(pathParent(source).c_str(), W_OK) < 0) return fail(what, source, errno);
        }
        std::string temporary = temporaryName(directory);
        if (!copyTree(source, temporary, st)) {
            int error = errno;
            removeQuietly(temporary);
            return op_.cancelled ? false : fail(what, failedAt_.empty() ? source : failedAt_, error);
        }
        // A long copy: the free name may be taken by now.
        if (!replace && exists(target)) target = pathJoin(directory, uniqueName(directory, pathName(target)));
        if (moving) sync();                     // before the only other copy goes away
        if (!install(temporary, target, replace)) {
            int error = errno;
            removeQuietly(temporary);
            return fail(what, source, error);
        }
        if (moving && !removeTree(source, st, false))
            return fail(tr("“%s” was copied, but the original could not be deleted. %s."),
                        failedAt_.empty() ? source : failedAt_, errno);
        if (op_.onCommitted) op_.onCommitted(source, target);
        return report(true);
    }

    bool erase(std::string path)
    {
        failedAt_.clear();
        while (path.size() > 1 && path.back() == '/') path.pop_back();
        const char* what = tr("“%s” could not be deleted. %s.");
        std::string name = pathName(path);
        struct stat st;
        if (name.empty() || name == "/" || name == "." || name == "..") return fail(what, path, EINVAL);
        if (lstat(path.c_str(), &st) < 0) return fail(what, path, errno);
        if (removeTree(path, st, true)) return report(true);
        return op_.cancelled ? false : fail(what, failedAt_.empty() ? path : failedAt_, errno);
    }

private:
    bool cancel()
    {
        op_.cancelled = true;
        errno = ECANCELED;
        return false;
    }
    bool failText(const std::string& text)
    {
        if (op_.error.empty()) op_.error = text;
        return false;
    }
    bool fail(const char* what, std::string path, int error)    // a copy: often failedAt_
    {
        failedAt_.clear();
        if (error == ENOSPC) full_ = true;
        return failText(format(what, pathName(path).c_str(), errorText(error).c_str()));
    }
    bool failAt(const std::string& path)        // keeps errno
    {
        if (failedAt_.empty()) failedAt_ = path;
        return false;
    }
    // Calls the user about 20 times a second, or every 8 MB on a fast disk.
    bool report(bool now = false)
    {
        if (op_.cancelled) return cancel();
        uint64_t time = nowMs();
        if (!op_.onProgress) return true;
        if (!now && time - reported_ < 50 && progress_.bytesDone - reportedBytes_ < (8u << 20)) return true;
        reported_ = time;
        reportedBytes_ = progress_.bytesDone;
        progress_.bytesTotal = std::max(progress_.bytesTotal, progress_.bytesDone);
        progress_.filesTotal = std::max(progress_.filesTotal, progress_.filesDone);
        return op_.onProgress(progress_) || cancel();
    }
    bool step(const std::string& path)
    {
        progress_.current = pathName(path);
        progress_.filesDone++;
        return report();
    }
    // An item that needed no work still counts, with everything in it.
    bool done(const std::string& path)
    {
        progress_.current = pathName(path);
        progress_.filesDone++;
        return report(true);
    }

    static std::string temporaryName(const std::string& directory)
    {
        static std::atomic<unsigned> counter{0};
        for (;;) {
            std::string path = pathJoin(directory, format(".copy-%d-%u", static_cast<int>(getpid()), counter++));
            if (!exists(path)) return path;
        }
    }
    void removeQuietly(const std::string& path)
    {
        struct stat st;
        std::string keep = failedAt_;
        bool cancelled = std::exchange(op_.cancelled, false);
        std::function<bool(const Progress&)> silent;
        std::swap(silent, op_.onProgress);
        if (lstat(path.c_str(), &st) == 0) removeTree(path, st, false);
        std::swap(silent, op_.onProgress);
        op_.cancelled = cancelled;
        failedAt_ = keep;
    }

    // Renames `from` to `to`.  What stood there is only deleted once that worked.
    bool install(const std::string& from, const std::string& to, bool replace)
    {
        if (!replace) return rename(from.c_str(), to.c_str()) == 0;
        std::string aside = temporaryName(pathParent(to));
        if (rename(to.c_str(), aside.c_str()) < 0) return false;
        if (rename(from.c_str(), to.c_str()) < 0) {
            int error = errno;
            rename(aside.c_str(), to.c_str());
            errno = error;
            return false;
        }
        removeQuietly(aside);
        return true;
    }

    bool copyTree(const std::string& from, const std::string& to, const struct stat& st)
    {
        mode_t mode = st.st_mode & 07777;
        // Set-id programs must not change hands together with their power.
        if (geteuid() != 0) mode &= 01777;
        bool link = S_ISLNK(st.st_mode);
        if (S_ISREG(st.st_mode)) {
            if (!copyData(from, to, st)) return failAt(from);
        } else if (link) {
            char destination[PATH_MAX];
            ssize_t n = readlink(from.c_str(), destination, sizeof(destination) - 1);
            if (n < 0) return failAt(from);
            destination[n] = 0;
            if (symlink(destination, to.c_str()) < 0) return failAt(from);
        } else if (S_ISDIR(st.st_mode)) {
            std::vector<std::string> names;
            if (!readNames(from, st, &names)) return failAt(from);
            if (mkdir(to.c_str(), 0700) < 0) return failAt(from);
            for (const std::string& name : names) {
                std::string child = pathJoin(from, name);
                struct stat inner;
                if (lstat(child.c_str(), &inner) < 0) {
                    if (errno == ENOENT) continue;      // deleted meanwhile
                    return failAt(child);
                }
                if (!copyTree(child, pathJoin(to, name), inner)) return false;
            }
        } else if (S_ISFIFO(st.st_mode)) {
            if (mkfifo(to.c_str(), 0600) < 0) return failAt(from);
        } else if (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode)) {
            if (mknod(to.c_str(), (st.st_mode & S_IFMT) | 0600, st.st_rdev) < 0) return failAt(from);
        } else {
            return step(from);          // a socket means nothing without its server
        }
        // The owner first: changing it clears the set-id bits.
        if (geteuid() == 0 && lchown(to.c_str(), st.st_uid, st.st_gid) < 0) return failAt(from);
        if (!link && chmod(to.c_str(), mode) < 0) return failAt(from);
        struct timespec times[2] = {st.st_atim, st.st_mtim};
        utimensat(AT_FDCWD, to.c_str(), times, AT_SYMLINK_NOFOLLOW);    // FAT cannot keep all
        return step(from);
    }

    bool copyData(const std::string& from, const std::string& to, const struct stat& st)
    {
        Fd in(open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
        struct stat now;
        if (!in.valid() || fstat(in.get(), &now) < 0) return false;
        if (!sameFile(st, now)) {
            errno = ELOOP;
            return false;
        }
        Fd out(open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
        if (!out.valid()) return false;
        progress_.current = pathName(from);
        if (!buffer_) buffer_.reset(new char[kBuffer]);
        for (;;) {
            ssize_t n = read(in.get(), buffer_.get(), kBuffer);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) return false;
            if (n == 0) break;
            if (!detail::writeAll(out.get(), buffer_.get(), static_cast<size_t>(n))) return false;
            progress_.bytesDone += static_cast<uint64_t>(n);
            if (!report()) return false;
        }
        // close() may be the first to report a failed write.
        return ::close(out.release()) == 0;
    }

    bool removeTree(const std::string& path, const struct stat& st, bool counted)
    {
        if (S_ISDIR(st.st_mode)) {
            std::vector<std::string> names;
            bool read = readNames(path, st, &names);
            // Our own read-only folders can be deleted after all.
            if (st.st_uid == geteuid() && (st.st_mode & 0700) != 0700 && chmod(path.c_str(), 0700) == 0 && !read) {
                names.clear();
                read = readNames(path, st, &names);
            }
            if (!read) return failAt(path);
            for (const std::string& name : names) {
                std::string child = pathJoin(path, name);
                struct stat inner;
                if (lstat(child.c_str(), &inner) < 0) {
                    if (errno == ENOENT) continue;
                    return failAt(child);
                }
                if (inner.st_dev != st.st_dev) {        // a disk is mounted here
                    errno = EBUSY;
                    return failAt(child);
                }
                if (!removeTree(child, inner, counted)) return false;
            }
            if (rmdir(path.c_str()) < 0) return failAt(path);
        } else if (unlink(path.c_str()) < 0) {
            return failAt(path);
        }
        if (!counted) return true;
        if (S_ISREG(st.st_mode)) progress_.bytesDone += static_cast<uint64_t>(st.st_size);
        return step(path);
    }

    FileOperation& op_;
    Progress progress_;
    std::string failedAt_;
    std::unique_ptr<char[]> buffer_;
    uint64_t reported_ = 0, reportedBytes_ = 0;
    bool full_ = false;
};

bool checkDirectory(FileOperation& op, const std::string& directory)
{
    if (isDirectory(directory)) return true;
    op.error = format(tr("The folder “%s” does not exist."), pathName(directory).c_str());
    return false;
}

}  // namespace

bool FileOperation::copy(const std::vector<std::string>& sources, const std::string& directory)
{
    Runner run(*this);
    run.begin();
    if (!checkDirectory(*this, directory)) return false;
    for (const std::string& source : sources) run.scan(source);
    bool ok = !cancelled;
    for (const std::string& source : sources) {
        if (run.stopped()) return false;
        ok = run.transfer(source, directory, "", false) && ok;
    }
    return ok && !cancelled;
}

bool FileOperation::move(const std::vector<std::string>& sources, const std::string& directory)
{
    Runner run(*this);
    run.begin();
    if (!checkDirectory(*this, directory)) return false;
    // Inside one file system an item moves in one step, whatever its size.
    struct stat there, st;
    if (stat(directory.c_str(), &there) < 0) std::memset(&there, 0, sizeof(there));
    for (const std::string& source : sources) {
        if (lstat(source.c_str(), &st) == 0 && st.st_dev == there.st_dev) run.countOne();
        else run.scan(source);
    }
    bool ok = !cancelled;
    for (const std::string& source : sources) {
        if (run.stopped()) return false;
        ok = run.transfer(source, directory, "", true) && ok;
    }
    return ok && !cancelled;
}

bool FileOperation::remove(const std::vector<std::string>& paths)
{
    Runner run(*this);
    run.begin();
    for (const std::string& path : paths) run.scan(path);
    bool ok = !cancelled;
    for (const std::string& path : paths) {
        if (run.stopped()) return false;
        ok = run.erase(path) && ok;
    }
    return ok && !cancelled;
}

bool detail::moveItem(const std::string& source, const std::string& directory, const std::string& name,
                      std::string* error)
{
    FileOperation op;
    Runner run(op);
    run.begin();
    bool ok = checkDirectory(op, directory) && run.transfer(source, directory, name, true);
    if (!ok && error) *error = op.error;
    return ok;
}

uint64_t treeSize(const std::string& path, const std::function<bool()>& cancelled)
{
    struct stat st;
    if ((cancelled && cancelled()) || lstat(path.c_str(), &st) < 0) return 0;
    uint64_t total = S_ISREG(st.st_mode) ? static_cast<uint64_t>(st.st_size) : 0;
    std::vector<std::string> names;
    if (S_ISDIR(st.st_mode) && readNames(path, st, &names))
        for (const std::string& name : names) {
            if (cancelled && cancelled()) break;
            total += treeSize(pathJoin(path, name), cancelled);
        }
    return total;
}

std::pair<std::string, std::string> detail::splitExtension(std::string_view name)
{
    size_t dot = name.rfind('.');
    auto whole = std::make_pair(std::string(name), std::string());
    if (dot == std::string_view::npos || dot == 0 || dot + 1 == name.size() || name.size() - dot > 11) return whole;
    for (char c : name.substr(dot + 1))         // "Dr. Who" has no extension
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return whole;
    std::string stem = lower(name.substr(0, dot));
    if (stem.size() > 4 && endsWith(stem, ".tar")) dot -= 4;
    return {std::string(name.substr(0, dot)), std::string(name.substr(dot))};
}

std::string uniqueName(const std::string& directory, const std::string& name)
{
    std::string full = pathJoin(directory, name);
    if (!exists(full)) return name;
    auto [stem, extension] = detail::splitExtension(name);
    // The dots in a folder's name are part of the name, except for bundles.
    if (isDirectory(full) && lower(extension) != ".miniapp") stem = name, extension.clear();
    int64_t number = 1;
    size_t space = stem.rfind(' ');
    if (space != std::string::npos && space > 0 && stem.size() - space <= 4 && stem[space + 1] != '0' &&
        parseInt(std::string_view(stem).substr(space + 1), &number) && number > 1)
        stem.resize(space);                     // "Report 2" -> "Report 3"
    else
        number = 1;
    for (;;) {
        std::string tail = format(" %lld", static_cast<long long>(++number)) + extension;
        while (stem.size() + tail.size() > 255 && !stem.empty()) {
            do stem.pop_back();                 // whole characters
            while (!stem.empty() && !utf8Valid(stem));
        }
        if (!exists(pathJoin(directory, stem + tail))) return stem + tail;
    }
}

}  // namespace base
