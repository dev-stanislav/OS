// Mounting, formatting and checking.  The disk that holds the running system is
// off limits, and formatting needs the name and the exact size of the device, so
// that a disk that was exchanged in the meantime is not erased by mistake.
#include "authd.h"

#include <base/files.h>
#include <base/strings.h>

#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace authd {

using base::format;
using base::rootPath;

namespace {

enum { kReadOnly = 1, kRemovable = 4 };         // si_blockdev.flags

template <size_t N> std::string text(const char (&field)[N]) { return std::string(field, strnlen(field, N)); }

std::string deviceName(const std::string& name) { return base::startsWith(name, "/dev/") ? name.substr(5) : name; }

// Names of folders in /Volumes and labels.
bool validVolumeName(const std::string& name, size_t limit)
{
    return !name.empty() && name.size() <= limit && name[0] != '.' && name[0] != '-' && base::trim(name) == name &&
           !base::contains(name, "/") && !base::contains(name, "\\") && !base::contains(name, ",");
}

}  // namespace

bool Authority::findDevice(const std::string& name, struct si_blockdev* out, Json* problem)
{
    std::vector<struct si_blockdev> devices = platform_->devices();
    for (const struct si_blockdev& d : devices) {
        if (text(d.name) != deviceName(name)) continue;
        *out = d;
        // The properties of a partition are those of its disk, too.
        for (const struct si_blockdev& parent : devices)
            if (text(parent.name) == text(d.parent)) out->flags |= parent.flags & (kReadOnly | kRemovable);
        return true;
    }
    *problem = failed(TEXT("There is no such disk."));
    return false;
}

// Neither the device nor a part of it is mounted, and it is not on the system's disk.
bool Authority::volumeFree(const struct si_blockdev& device, Json* problem)
{
    std::string name = text(device.name), disk = text(device.parent).empty() ? name : text(device.parent);
    std::vector<struct si_blockdev> devices = platform_->devices();
    for (const struct si_mount& m : platform_->mounts()) {
        std::string source = deviceName(text(m.source)), parent;
        for (const struct si_blockdev& d : devices)
            if (text(d.name) == source) parent = text(d.parent);
        if (text(m.target) == "/" && (source == disk || parent == disk)) {
            *problem = refusal("denied", TEXT("The running system is on this disk."));
            return false;
        }
        if (source == name || parent == name || source == disk) {
            *problem = failed(TEXT("The disk is in use. Eject it first."));
            return false;
        }
    }
    return true;
}

Json Authority::mountVolume(Caller& caller, const Json& m)
{
    struct si_blockdev device;
    Json problem;
    if (!findDevice(m["device"].asString(), &device, &problem)) return problem;
    // Everybody may use the stick they plugged in; other disks are the
    // administrator's business.
    if (!(device.flags & kRemovable) && !authorized(caller))
        return refusal("auth_required", TEXT("The password of an administrator is needed."));

    Lock lock(&volumesMutex_);
    std::string name = text(device.name), folder = m["name"].asString(name), type = m["type"].asString();
    if (!validVolumeName(folder, 64)) return failed(TEXT("The name of the volume is not valid."));
    if (!type.empty() && type != "mnfs" && type != "fat") return failed(TEXT("The format of the volume is not known."));
    for (const struct si_mount& mounted : platform_->mounts())
        if (deviceName(text(mounted.source)) == name) return failed(TEXT("The volume is mounted already."));

    std::string volumes = rootPath("/Volumes");
    folder = base::uniqueName(volumes, folder);
    std::string target = volumes + "/" + folder;
    if (mkdir(target.c_str(), 0755) < 0) return failed(TEXT("The volume could not be opened."), std::strerror(errno));
    // Programs and devices on a foreign disk must not give anybody rights.
    uint32_t flags = MS_NOSUID | MS_NODEV;
    if (m["readonly"].asBool() || device.flags & kReadOnly) flags |= MS_RDONLY;
    int error = EINVAL;
    for (const char* candidate : {"mnfs", "fat"}) {
        if (!type.empty() && type != candidate) continue;
        // FAT knows no owners: the files belong to whoever mounts them.
        std::string options = std::strcmp(candidate, "fat") ? "" :
            format("uid=%u,gid=%u,umask=022", static_cast<unsigned>(caller.uid),
                                                                          static_cast<unsigned>(caller.gid));
        if (!platform_->mount(name, target, candidate, flags, options)) {
            error = errno;
            continue;
        }
        Json answer = success();
        answer.set("path", "/Volumes/" + folder);
        answer.set("type", candidate);
        return answer;
    }
    rmdir(target.c_str());
    return failed(TEXT("The volume could not be opened."), std::strerror(error));
}

Json Authority::unmountVolume(Caller& caller, const Json& m)
{
    struct si_blockdev device;
    Json problem;
    if (!findDevice(m["device"].asString(), &device, &problem)) return problem;
    if (!(device.flags & kRemovable) && !authorized(caller))
        return refusal("auth_required", TEXT("The password of an administrator is needed."));
    Lock lock(&volumesMutex_);
    for (const struct si_mount& mounted : platform_->mounts()) {
        if (deviceName(text(mounted.source)) != text(device.name)) continue;
        std::string target = text(mounted.target);
        if (!base::startsWith(target, "/Volumes/")) return refusal("denied", TEXT("The system needs this volume."));
        if (!platform_->unmount(rootPath(target))) {
            if (errno == EBUSY) return failed(TEXT("Files on this volume are in use."));
            return failed(TEXT("The volume could not be ejected."), std::strerror(errno));
        }
        rmdir(rootPath(target).c_str());        // only succeeds when it is the empty mount point
        return success();
    }
    return failed(TEXT("The volume is not mounted."));
}

Json Authority::formatVolume(const Json& m, const Progress& progress)
{
    struct si_blockdev device;
    Json problem;
    const std::string &type = m["type"].asString(), &label = m["label"].asString();
    if (type != "mnfs" && type != "fat32") return failed(TEXT("The format of the volume is not known."));
    if (!label.empty() && !validVolumeName(label, type == "fat32" ? 11 : 31))
        return failed(TEXT("The name of the volume is not valid."));
    Lock lock(&volumesMutex_);
    if (!findDevice(m["device"].asString(), &device, &problem)) return problem;
    if (m["confirm"].asString() != text(device.name) || static_cast<uint64_t>(m["size"].asInt()) != device.size)
        return refusal("denied", TEXT("The confirmation does not match the disk."));
    if (!volumeFree(device, &problem)) return problem;
    if (device.flags & kReadOnly) return failed(TEXT("The disk is read-only."));

    std::vector<std::string> argv = {rootPath("/System/Commands/mkfs"), "-t", type};
    if (!label.empty()) argv.insert(argv.end(), {"-L", label});
    argv.push_back("/dev/" + text(device.name));
    base::CommandOptions options;
    options.outputLimit = 64 << 10;
    options.onOutput = [&](const std::string& chunk) {
        Json event = Json::object();
        event.set("output", chunk);
        if (progress) progress(event);
    };
    base::CommandResult result = platform_->run(argv, options);
    if (result.status)
        return failed(TEXT("The disk could not be formatted."), format("status %d %.300s", result.status, result.output.c_str()));
    return success();
}

Json Authority::checkVolume(const Json& m, const Progress& progress)
{
    struct si_blockdev device;
    Json problem;
    bool repair = m["repair"].asBool(false);
    Lock lock(&volumesMutex_);
    if (!findDevice(m["device"].asString(), &device, &problem)) return problem;
    for (const struct si_mount& mounted : platform_->mounts())
        if (deviceName(text(mounted.source)) == text(device.name))
            return failed(TEXT("The disk is in use. Eject it first."));
    if (repair && device.flags & kReadOnly) return failed(TEXT("The disk is read-only."));
    std::vector<std::string> argv = {rootPath("/System/Commands/fsck"), repair ? "-y" : "-n", "/dev/" + text(device.name)};
    base::CommandOptions options;
    options.outputLimit = 24 << 10;             // the answer is one packet
    options.onOutput = [&](const std::string& chunk) {
        Json event = Json::object();
        event.set("output", chunk);
        if (progress) progress(event);
    };
    base::CommandResult result = platform_->run(argv, options);
    // The usual codes: 0 no errors, 1 errors corrected, 4 errors left.
    if (result.status != 0 && result.status != 1 && result.status != 4)
        return failed(TEXT("The disk could not be checked."), format("status %d %.300s", result.status, result.output.c_str()));
    Json answer = success();
    answer.set("clean", result.status != 4);
    answer.set("repaired", result.status == 1);
    answer.set("output", result.output);
    return answer;
}

}  // namespace authd
