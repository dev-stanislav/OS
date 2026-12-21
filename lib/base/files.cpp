#include <base/files.h>
#include <base/strings.h>
#include <base/system.h>

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/file.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "internal.h"

namespace base {

// --- Paths -----------------------------------------------------------------

std::string pathJoin(std::string_view a, std::string_view b)
{
    if (a.empty() || startsWith(b, "/")) return std::string(b);
    if (b.empty()) return std::string(a);
    std::string out(a);
    if (out.back() != '/') out.push_back('/');
    return out.append(b);
}

static std::string_view withoutTrailingSlashes(std::string_view path)
{
    while (path.size() > 1 && path.back() == '/') path.remove_suffix(1);
    return path;
}

std::string pathParent(std::string_view path)
{
    path = withoutTrailingSlashes(path);
    size_t slash = path.rfind('/');
    if (slash == std::string_view::npos) return ".";
    return std::string(slash ? withoutTrailingSlashes(path.substr(0, slash)) : path.substr(0, 1));
}

std::string pathName(std::string_view path)
{
    path = withoutTrailingSlashes(path);
    size_t slash = path.rfind('/');
    if (slash == std::string_view::npos || path.size() == 1) return std::string(path);
    return std::string(path.substr(slash + 1));
}

// ".bashrc" has no extension, neither has "name.".
static size_t extensionDot(std::string_view name)
{
    size_t dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0 || dot + 1 == name.size() ? name.size() : dot;
}

std::string pathStem(std::string_view path)
{
    std::string name = pathName(path);
    return name.substr(0, extensionDot(name));
}

std::string pathExtension(std::string_view path)
{
    std::string name = pathName(path);
    size_t dot = extensionDot(name);
    return dot < name.size() ? lower(name.substr(dot + 1)) : "";
}

std::string pathNormalize(std::string_view path)
{
    bool absolute = startsWith(path, "/");
    std::vector<std::string> out;
    for (std::string& part : split(path, '/', false)) {
        if (part == ".") continue;
        if (part == ".." && !out.empty() && out.back() != "..") out.pop_back();
        else if (part != ".." || !absolute) out.push_back(std::move(part));
    }
    std::string text = (absolute ? "/" : "") + join(out, "/");
    return text.empty() ? "." : text;
}

std::string pathDisplay(std::string_view path)
{
    std::string home = homeDir();
    if (home.size() > 1 && startsWith(path, home) &&
        (path.size() == home.size() || path[home.size()] == '/'))
        return "~" + std::string(path.substr(home.size()));
    return std::string(path);
}

std::string rootPath(const std::string& path)
{
#ifndef __minios__
    const char* root = std::getenv("MINIOS_ROOT");
    if (!root || !*root || !startsWith(path, "/")) return path;
    std::string prefix(withoutTrailingSlashes(root));
    // Tolerate a path that already went through here.
    if (prefix == "/" || path == prefix || startsWith(path, prefix + "/")) return path;
    return path == "/" ? prefix : prefix + path;
#else
    return path;
#endif
}

std::string homeDir()
{
    const char* home = std::getenv("HOME");
    if (home && home[0] == '/') return std::string(withoutTrailingSlashes(home));
    std::string fromDatabase = currentUser().home;
    return fromDatabase.empty() ? rootPath("/Temporary") : fromDatabase;
}

std::string userDir(const char* name)
{
    return name && *name ? pathJoin(homeDir(), name) : homeDir();
}

std::string appDataDir(const char* app)
{
    std::string path = homeDir() + "/Library/Application Support/" + app;
    makeDirs(path);
    return path;
}

// --- Whole files -------------------------------------------------------------

namespace detail {

bool writeAll(int fd, const char* data, size_t size)
{
    while (size) {
        ssize_t n = write(fd, data, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            if (!n) errno = EIO;
            return false;
        }
        data += n;
        size -= static_cast<size_t>(n);
    }
    return true;
}

static std::string temporaryName(const std::string& path)
{
    static std::atomic<unsigned> counter{0};
    // Together with the pid unique among the living; O_EXCL catches leftovers.
    return pathJoin(pathParent(path), format(".%.200s.tmp-%d-%u", pathName(path).c_str(),
                                             static_cast<int>(getpid()), counter++));
}

bool replaceFile(const std::string& path, std::string_view data, const ReplaceOptions& options)
{
    std::string target = path;
    struct stat old;
    bool present = lstat(path.c_str(), &old) == 0;
    if (present && S_ISLNK(old.st_mode) && options.followLink) {
        char resolved[PATH_MAX];
        if (!realpath(path.c_str(), resolved)) return false;    // dangling link
        target = resolved;
        present = stat(resolved, &old) == 0;
    }
    if (present && S_ISDIR(old.st_mode)) {
        errno = EISDIR;
        return false;
    }
    if (present && (S_ISCHR(old.st_mode) || S_ISBLK(old.st_mode) || S_ISFIFO(old.st_mode))) {
        Fd device(open(target.c_str(), O_WRONLY | O_CLOEXEC));
        return device.valid() && writeAll(device.get(), data.data(), data.size());
    }

    std::string temporary;
    Fd fd;
    for (int attempt = 0; !fd.valid() && attempt < 100; attempt++) {
        temporary = temporaryName(target);
        fd.reset(open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                      static_cast<mode_t>(options.mode)));
        if (!fd.valid() && errno != EEXIST) return false;
    }
    if (!fd.valid()) return false;

    bool ok = true;
    if (present && !S_ISLNK(old.st_mode)) {
        // The owner first: changing it clears the set-id bits.  When somebody
        // else's file cannot be given back, those bits must not survive.
        mode_t mode = old.st_mode & 07777;
        if ((old.st_uid != geteuid() || old.st_gid != getegid()) &&
            fchown(fd.get(), old.st_uid, old.st_gid) < 0)
            mode &= 0777;
        ok = fchmod(fd.get(), mode) == 0;
    } else if (options.inheritOwner && geteuid() == 0) {
        struct stat parent;
        ok = stat(pathParent(target).c_str(), &parent) == 0 &&
             fchown(fd.get(), parent.st_uid, parent.st_gid) == 0;
    }
    ok = ok && writeAll(fd.get(), data.data(), data.size()) && fsync(fd.get()) == 0;
    ok = ok && rename(temporary.c_str(), target.c_str()) == 0;
    if (!ok) {
        int error = errno;
        unlink(temporary.c_str());
        errno = error;
        return false;
    }
    // Without this the rename itself may be lost.  Not every file system can.
    Fd directory(open(pathParent(target).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (directory.valid()) fsync(directory.get());
    return true;
}

FileLock::FileLock(const std::string& path, int mode)
{
    fd_.reset(open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, static_cast<mode_t>(mode)));
    if (!fd_.valid()) return;
    while (flock(fd_.get(), LOCK_EX) < 0) {
        if (errno == EINTR) continue;
        fd_.reset();
        return;
    }
}

}  // namespace detail

bool exists(const std::string& path)
{
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}
bool isDirectory(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool readFile(const std::string& path, std::string* out, size_t limit)
{
    out->clear();
    detail::Fd fd(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    struct stat st;
    if (!fd.valid() || fstat(fd.get(), &st) < 0) return false;
    if (S_ISDIR(st.st_mode)) {
        errno = EISDIR;
        return false;
    }
    if (st.st_size > 0 && static_cast<uint64_t>(st.st_size) > limit) {
        errno = EFBIG;
        return false;
    }
    // The size is only a hint: files grow, and devices report none.
    size_t have = 0, step = st.st_size > 0 ? static_cast<size_t>(st.st_size) + 1 : 4096;
    for (;;) {
        if (out->size() < have + step) out->resize(have + step);
        ssize_t n = read(fd.get(), out->data() + have, out->size() - have);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || (have += static_cast<size_t>(n)) > limit) {
            if (n >= 0) errno = EFBIG;
            int error = errno;
            out->clear();
            errno = error;
            return false;
        }
        if (!n) break;
        step = out->size() == have ? std::max<size_t>(4096, have / 2) : out->size() - have;
    }
    out->resize(have);
    return true;
}

bool writeFile(const std::string& path, std::string_view data, int mode)
{
    detail::ReplaceOptions options;
    options.mode = mode;
    return detail::replaceFile(path, data, options);
}

bool makeDirs(const std::string& path, int mode)
{
    if (path.empty()) return errno = ENOENT, false;
    if (isDirectory(path)) return true;
    std::string parent = pathParent(path);
    if (parent != path && parent != "." && !makeDirs(parent, mode)) return false;
    if (mkdir(path.c_str(), static_cast<mode_t>(mode)) == 0) return true;
    if (errno != EEXIST) return false;
    if (isDirectory(path)) return true;         // somebody else was faster
    errno = ENOTDIR;
    return false;
}

bool listDir(const std::string& path, std::vector<DirEntry>* out, bool hidden, bool directoriesFirst)
{
    out->clear();
    DIR* dir = opendir(path.c_str());
    if (!dir) return false;
    int error = 0;
    for (;;) {
        errno = 0;
        struct dirent* e = readdir(dir);
        if (!e) {
            error = errno;
            break;
        }
        if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..")) continue;
        if (!hidden && e->d_name[0] == '.') continue;
        DirEntry entry;
        entry.name = e->d_name;
        std::string full = pathJoin(path, entry.name);
        if (lstat(full.c_str(), &entry.st) < 0) continue;       // deleted meanwhile
        entry.link = S_ISLNK(entry.st.st_mode);
        entry.directory = entry.link ? isDirectory(full) : S_ISDIR(entry.st.st_mode);
        out->push_back(std::move(entry));
    }
    closedir(dir);
    std::sort(out->begin(), out->end(), [&](const DirEntry& a, const DirEntry& b) {
        if (directoriesFirst && a.directory != b.directory) return a.directory;
        return naturalCompare(a.name, b.name) < 0;
    });
    errno = error;
    return !error;
}

}  // namespace base
