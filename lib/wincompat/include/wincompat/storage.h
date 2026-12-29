#pragma once
#include <base/files.h>
#include <base/strings.h>
#include <wincompat/runtime.h>
#include <wincompat/install.h>
#include <tls/tls.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <cerrno>

namespace wincompat
{
// MiniOS is responsible for persistence. The interpreter only sees the
// bytes in its private drive. No Windows path is used as a MiniOS filename.
class Storage
{
public:
    bool attach(Runtime& runtime, std::string_view image, string& error, const string& program)
    {
        uint8_t digest[32];
        tls_sha256(image.data(), image.size(), digest);
        path = base::pathJoin(base::appDataDir("winexe"), base::hex(digest, sizeof digest) + ".dat");
        if (!read(path, original)) {
            error = "Cannot read application data";
            return false;
        }
        if (!runtime.restore(original)) {
            error = runtime.error();
            return false;
        }
        return mountAssets(runtime, program, error);
    }

    bool commit(Runtime& runtime, string& error)
    {
        if (!runtime.modified() || runtime.hasPrograms() || runtime.state() == State::Error ||
            runtime.state() == State::Running || runtime.state() == State::Sleeping || runtime.exitCode() == 130) return true;
        string lock = path + ".lock";
        int fd = open(lock.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB) < 0) {
            if (fd >= 0) close(fd);
            error = "Cannot lock application data";
            return false;
        }
        string current;
        bool ok = read(path, current);
        if (ok && current != original) {
            error = "Another copy of this program changed its data. Restart to reload it.";
            ok = false;
        }
        string updated = runtime.snapshot();
        if (ok && updated != original) {
            string backup = path + ".bak";
            if (!original.empty()) ok = regular(backup) && base::writeFile(backup, original, 0600);
            if (ok) ok = base::writeFile(path, updated, 0600);
        }
        close(fd);
        if (!ok) {
            if (error.empty()) error = "Could not save application data";
            return false;
        }
        original = std::move(updated);
        runtime.saved();
        return true;
    }

private:
    string path, original;
    static bool regular(const string& file)
    {
        struct stat st;
        return lstat(file.c_str(), &st) == 0 ? S_ISREG(st.st_mode) : errno == ENOENT;
    }

    static bool read(const string& file, string& bytes)
    {
        bytes.clear();
        if (!regular(file)) return false;
        return !base::exists(file) || base::readFile(file, &bytes, (32 << 20) + 131072);
    }
};
}
