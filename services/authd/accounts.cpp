// passwd, group and shadow in /System/Config.  One lock covers the three files,
// each is replaced atomically, and the order of the steps makes a crash
// harmless: a new account becomes visible with its last step (passwd), a removed
// one disappears with its first.
#include "authd.h"

#include <base/files.h>
#include <base/strings.h>

#include <crypt.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>

namespace authd {
namespace {

using Row = std::vector<std::string>;
using Table = std::vector<Row>;

constexpr uid_t kFirst = 1000, kLast = 59999;
constexpr gid_t kUsers = 100;
constexpr size_t kLimit = 4u << 20;

std::string configPath(const char* file) { return base::rootPath(std::string("/System/Config/") + file); }

class DatabaseLock {
public:
    DatabaseLock() : fd_(open(configPath(".pwd.lock").c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600))
    {
        while (fd_ >= 0 && flock(fd_, LOCK_EX) < 0) {
            if (errno == EINTR) continue;
            close(fd_);
            fd_ = -1;
        }
    }
    ~DatabaseLock()
    {
        if (fd_ >= 0) close(fd_);
    }
    DatabaseLock(const DatabaseLock&) = delete;
    DatabaseLock& operator=(const DatabaseLock&) = delete;
    bool held() const { return fd_ >= 0; }

private:
    int fd_;
};

// Splitting and joining loses nothing, so lines that make no sense survive.
bool readTable(const char* file, Table* table)
{
    std::string text;
    table->clear();
    if (!base::readFile(configPath(file), &text, kLimit)) return false;
    for (const std::string& line : base::split(text, '\n')) table->push_back(base::split(line, ':'));
    if (!table->empty() && table->back().size() == 1 && table->back()[0].empty()) table->pop_back();
    base::wipe(&text);
    return true;
}
bool writeTable(const char* file, const Table& table, int mode)
{
    std::string text;
    for (const Row& row : table) text += base::join(row, ":") + "\n";
    bool ok = base::writeFile(configPath(file), text, mode);
    base::wipe(&text);
    return ok;
}

Row* find(Table& table, const std::string& name, size_t fields)
{
    for (Row& row : table)
        if (row.size() >= fields && row[0] == name) return &row;
    return nullptr;
}

bool parse(const Row& row, Account* out)
{
    int64_t uid, gid;
    if (row.size() != 7 || row[0].empty() || !base::parseInt(row[2], &uid) || !base::parseInt(row[3], &gid) ||
        uid < 0 || gid < 0 || uid >= UINT32_MAX || gid >= UINT32_MAX)
        return false;
    out->name = row[0];
    out->uid = static_cast<uid_t>(uid);
    out->gid = static_cast<gid_t>(gid);
    out->fullName = row[4];
    out->home = row[5];
    out->shell = row[6];
    return true;
}

template <class F> bool findAccountIf(F matches, Account* out)
{
    Table passwd, shadow;
    if (!readTable("passwd", &passwd)) return false;
    for (const Row& row : passwd) {
        Account a;
        if (!parse(row, &a) || !matches(a)) continue;
        Row* secret = readTable("shadow", &shadow) ? find(shadow, a.name, 2) : nullptr;
        a.hash = secret ? (*secret)[1] : "*";
        *out = std::move(a);
        return true;
    }
    return false;
}

Row members(const Row& group) { return base::split(group[3], ',', false); }

// People who can administer the system and are able to log in.
size_t countAdministrators(const Table& passwd, Table& group)
{
    Row* wheel = find(group, "wheel", 4);
    size_t count = 0;
    if (!wheel) return 0;
    Row names = members(*wheel);
    for (const Row& row : passwd) {
        Account a;
        if (parse(row, &a) && isPerson(a) && std::find(names.begin(), names.end(), a.name) != names.end()) count++;
    }
    return count;
}

void setMember(Row* group, const std::string& name, bool member)
{
    Row names = members(*group);
    names.erase(std::remove(names.begin(), names.end(), name), names.end());
    if (member) names.push_back(name);
    (*group)[3] = base::join(names, ",");
}

bool makeHash(const std::string& password, std::string* out)
{
    char setting[CRYPT_OUTPUT_SIZE], hash[CRYPT_OUTPUT_SIZE];
    if (!crypt_gensalt(nullptr, 0, setting) || !crypt_r(password.c_str(), setting, hash) || hash[0] != '$') return false;
    *out = hash;
    explicit_bzero(hash, sizeof(hash));
    return true;
}
bool storeHash(const std::string& name, const std::string& hash)
{
    Table shadow;
    if (!readTable("shadow", &shadow) && errno != ENOENT) return false;
    std::string today = base::format("%lld", static_cast<long long>(time(nullptr) / 86400));
    if (Row* row = find(shadow, name, 3)) {
        (*row)[1] = hash;
        (*row)[2] = today;
    } else {
        shadow.push_back({name, hash, today, "0", "99999", "7", "", "", ""});
    }
    return writeTable("shadow", shadow, 0600);
}
void dropHash(const std::string& name)
{
    Table shadow;
    if (!readTable("shadow", &shadow)) return;
    shadow.erase(std::remove_if(shadow.begin(), shadow.end(), [&](const Row& r) { return r[0] == name; }), shadow.end());
    writeTable("shadow", shadow, 0600);
}

// Nobody else can enter `path` yet, so nothing in it changes under our feet.
bool chownTree(const std::string& path, uid_t uid, gid_t gid)
{
    struct stat st;
    if (lstat(path.c_str(), &st) < 0) return false;
    std::vector<base::DirEntry> entries;
    if (S_ISDIR(st.st_mode)) {
        if (!base::listDir(path, &entries, true)) return false;
        for (const base::DirEntry& e : entries)
            if (!chownTree(e.path(path), uid, gid)) return false;
    }
    return lchown(path.c_str(), uid, gid) == 0;
}

bool createHome(const std::string& home, uid_t uid)
{
    std::string fresh = base::pathJoin(base::pathParent(home), ".new-" + base::pathName(home));
    base::FileOperation op;
    if (base::exists(fresh)) op.remove({fresh});        // left behind by a crash
    std::vector<base::DirEntry> entries;
    std::vector<std::string> sources;
    std::string skeleton = configPath("skel");
    bool ok = mkdir(fresh.c_str(), 0700) == 0;
    if (ok && base::listDir(skeleton, &entries, true)) {
        for (const base::DirEntry& e : entries) sources.push_back(e.path(skeleton));
        ok = op.copy(sources, fresh);
    }
    for (const char* name : {"Desktop", "Documents", "Downloads", "Pictures", "Music", "Library/Preferences"})
        ok = ok && base::makeDirs(fresh + "/" + name);
    ok = ok && chownTree(fresh, uid, kUsers) && rename(fresh.c_str(), home.c_str()) == 0;
    if (!ok) {
        int error = errno;
        base::logError("home directory %s: %s %s", home.c_str(), std::strerror(error), op.error.c_str());
        op.remove({fresh});
    }
    return ok;
}

// Also above the owners of abandoned home directories: their files must not fall
// to somebody new.
uid_t freeUid(const Table& passwd)
{
    uid_t highest = kFirst - 1;
    Account a;
    for (const Row& row : passwd)
        if (parse(row, &a) && isPerson(a)) highest = std::max(highest, a.uid);
    std::vector<base::DirEntry> homes;
    base::listDir(base::rootPath("/Users"), &homes, true);
    for (const base::DirEntry& e : homes)
        if (e.st.st_uid >= kFirst && e.st.st_uid <= kLast) highest = std::max(highest, static_cast<uid_t>(e.st.st_uid));
    return highest + 1;
}

const char kDatabase[] = TEXT("The user database could not be changed.");
const char kNoUser[] = TEXT("There is no such user.");
const char kLastAdmin[] = TEXT("The last administrator must stay one.");

}  // namespace

bool findAccount(const std::string& name, Account* out)
{
    return findAccountIf([&](const Account& a) { return a.name == name; }, out);
}
bool findAccount(uid_t uid, Account* out)
{
    return findAccountIf([&](const Account& a) { return a.uid == uid; }, out);
}
bool isPerson(const Account& a) { return a.uid >= kFirst && a.uid <= kLast; }

bool isAdministrator(const std::string& name)
{
    Table group;
    Row* wheel = readTable("group", &group) ? find(group, "wheel", 4) : nullptr;
    if (!wheel || name.empty()) return false;
    Row names = members(*wheel);
    return std::find(names.begin(), names.end(), name) != names.end();
}

bool validUserName(const std::string& name)
{
    if (name.empty() || name.size() > 32 || name[0] < 'a' || name[0] > 'z') return false;
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    return name != "shared";                    // /Users/Shared
}

const char* checkNewPassword(const std::string& password)
{
    if (base::utf8Length(password) < 4) return TEXT("The password must have at least 4 characters.");
    if (password.size() > 256) return TEXT("The password is too long.");
    return nullptr;
}
const char* checkFullName(const std::string& name)
{
    // ':' and ',' separate fields in passwd.
    bool ok = !base::trim(name).empty() && name.size() <= 100 && name.find_first_of(":,") == std::string::npos;
    return ok ? nullptr : TEXT("The full name is empty, too long or contains “:” or “,”.");
}

const char* addAccount(const std::string& name, const std::string& fullName, const std::string& password,
                       bool admin, uid_t* uid)
{
    if (!validUserName(name))
        return TEXT("The user name must begin with a letter and consist of a-z, 0-9, “-” and “_”.");
    if (const char* problem = checkFullName(fullName)) return problem;
    if (const char* problem = checkNewPassword(password)) return problem;
    std::string hash;
    if (!makeHash(password, &hash)) return TEXT("The password could not be encrypted.");

    DatabaseLock lock;
    Table passwd, group;
    if (!lock.held() || !readTable("passwd", &passwd) || !readTable("group", &group)) return kDatabase;
    if (find(passwd, name, 1) || find(group, name, 1)) return TEXT("This user name is taken already.");
    std::string home = "/Users/" + name;
    if (base::exists(base::rootPath(home))) return TEXT("A folder with this name exists already in Users.");
    *uid = freeUid(passwd);
    if (*uid > kLast) return TEXT("There are too many users.");
    Row* wheel = find(group, "wheel", 4);
    if (admin && !wheel) return kDatabase;

    if (!createHome(base::rootPath(home), *uid)) return TEXT("The home folder could not be created.");
    if (admin) setMember(wheel, name, true);
    passwd.push_back({name, "x", base::format("%u", static_cast<unsigned>(*uid)),
                      base::format("%u", static_cast<unsigned>(kUsers)),
                      base::trim(fullName), home, "/System/Commands/sh"});
    if (storeHash(name, hash) && (!admin || writeTable("group", group, 0644)) && writeTable("passwd", passwd, 0644))
        return nullptr;
    // Undo: without the line in passwd the rest means nothing, but tidy up.
    if (admin && readTable("group", &group) && (wheel = find(group, "wheel", 4))) {
        setMember(wheel, name, false);
        writeTable("group", group, 0644);
    }
    dropHash(name);
    base::FileOperation op;
    op.remove({base::rootPath(home)});
    return kDatabase;
}

const char* removeAccount(const std::string& name, bool deleteHome)
{
    DatabaseLock lock;
    Table passwd, group;
    if (!lock.held() || !readTable("passwd", &passwd) || !readTable("group", &group)) return kDatabase;
    Row* row = find(passwd, name, 7);
    Account account;
    if (!row || !parse(*row, &account)) return kNoUser;
    if (!isPerson(account)) return TEXT("System accounts cannot be removed.");
    bool admin = isAdministrator(name);
    if (admin && countAdministrators(passwd, group) <= 1) return kLastAdmin;

    passwd.erase(passwd.begin() + (row - passwd.data()));
    if (!writeTable("passwd", passwd, 0644)) return kDatabase;
    bool changed = false;
    for (Row& g : group) {
        if (g.size() < 4) continue;
        std::string before = g[3];
        setMember(&g, name, false);
        changed = changed || g[3] != before;
    }
    if (changed) writeTable("group", group, 0644);
    dropHash(name);

    // Only the place where homes live, and never through a link.
    std::string home = base::rootPath("/Users/" + name);
    struct stat st;
    if (deleteHome && account.home == "/Users/" + name && lstat(home.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        base::FileOperation op;
        if (!op.remove({home})) {
            base::logError("%s", op.error.c_str());
            return TEXT("The user was removed, but not all files of the home folder.");
        }
    }
    return nullptr;
}

const char* setPassword(const std::string& name, const std::string& password)
{
    if (const char* problem = checkNewPassword(password)) return problem;
    std::string hash;
    Account account;
    if (!makeHash(password, &hash)) return TEXT("The password could not be encrypted.");
    DatabaseLock lock;
    if (!lock.held()) return kDatabase;
    if (!findAccount(name, &account)) return kNoUser;
    return storeHash(name, hash) ? nullptr : kDatabase;
}

const char* setAdministrator(const std::string& name, bool admin)
{
    DatabaseLock lock;
    Table passwd, group;
    if (!lock.held() || !readTable("passwd", &passwd) || !readTable("group", &group)) return kDatabase;
    Row *row = find(passwd, name, 7), *wheel = find(group, "wheel", 4);
    Account account;
    if (!row || !parse(*row, &account) || !isPerson(account)) return kNoUser;
    if (!wheel) return kDatabase;
    if (isAdministrator(name) == admin) return nullptr;
    if (!admin && countAdministrators(passwd, group) <= 1) return kLastAdmin;
    setMember(wheel, name, admin);
    return writeTable("group", group, 0644) ? nullptr : kDatabase;
}

const char* setFullName(const std::string& name, const std::string& fullName)
{
    if (const char* problem = checkFullName(fullName)) return problem;
    DatabaseLock lock;
    Table passwd;
    if (!lock.held() || !readTable("passwd", &passwd)) return kDatabase;
    Row* row = find(passwd, name, 7);
    if (!row) return kNoUser;
    (*row)[4] = base::trim(fullName);
    return writeTable("passwd", passwd, 0644) ? nullptr : kDatabase;
}

}  // namespace authd
