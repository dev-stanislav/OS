// The user database.  Read directly, so that native tests can use a test root.
#include <base/files.h>
#include <base/strings.h>
#include <base/system.h>

#include <unistd.h>

#include <algorithm>

namespace base {
namespace {

std::vector<UserInfo> readUsers()
{
    std::string passwd, group;
    std::vector<UserInfo> users;
    if (!readFile(rootPath("/System/Config/passwd"), &passwd, 4u << 20)) return users;
    std::vector<std::string> wheel;
    int64_t wheelId = 0;
    if (readFile(rootPath("/System/Config/group"), &group, 4u << 20))
        for (const std::string& line : split(group, '\n')) {
            std::vector<std::string> f = split(line, ':');
            if (f.size() != 4 || f[0] != "wheel") continue;
            parseInt(f[2], &wheelId);
            wheel = split(f[3], ',', false);
        }
    for (const std::string& line : split(passwd, '\n')) {
        std::vector<std::string> f = split(line, ':');
        int64_t uid, gid;
        if (f.size() != 7 || f[0].empty() || !parseInt(f[2], &uid) || !parseInt(f[3], &gid) ||
            uid < 0 || gid < 0 || uid >= UINT32_MAX || gid >= UINT32_MAX)
            continue;
        UserInfo u;
        u.name = f[0];
        u.fullName = split(f[4], ',')[0];
        if (u.fullName.empty()) u.fullName = u.name;
        u.home = rootPath(f[5]);
        u.shell = f[6];
        u.uid = static_cast<uid_t>(uid);
        u.gid = static_cast<gid_t>(gid);
        u.admin = uid == 0 || gid == wheelId || std::find(wheel.begin(), wheel.end(), u.name) != wheel.end();
        users.push_back(std::move(u));
    }
    return users;
}

}  // namespace

std::vector<UserInfo> systemUsers()
{
    std::vector<UserInfo> people;
    for (UserInfo& u : readUsers())
        if (u.uid >= 1000 && u.uid < 60000) people.push_back(std::move(u));
    return people;
}

UserInfo currentUser()
{
    uid_t uid = getuid();
    for (UserInfo& u : readUsers())
        if (u.uid == uid) return u;
    UserInfo unknown;
    unknown.uid = uid;
    unknown.gid = getgid();
    unknown.name = unknown.fullName = uid ? format("%u", static_cast<unsigned>(uid)) : "root";
    unknown.admin = uid == 0;
    return unknown;
}

}  // namespace base
