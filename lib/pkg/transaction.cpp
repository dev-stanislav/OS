// Installing, removing and rolling back as transactions; see internal.h.
#include "internal.h"

#include <base/system.h>
#include <tls/tls.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace pkg {

using base::Json;
using base::rootPath;

void (*stepHook)(const char* step);
static void step(const char* what)
{
    if (stepHook) stepHook(what);
}

// --- File helpers -------------------------------------------------------------------
bool lexists(const std::string& path)
{
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}
std::string errnoText(const std::string& path) { return path + ": " + strerror(errno); }

bool removeTree(const std::string& path)
{
    struct stat st;
    if (lstat(path.c_str(), &st) < 0) return errno == ENOENT;
    if (!S_ISDIR(st.st_mode)) return unlink(path.c_str()) == 0;
    chmod(path.c_str(), 0700);
    std::vector<std::string> names;
    DIR* dir = opendir(path.c_str());
    if (!dir) return false;
    while (struct dirent* e = readdir(dir)) names.push_back(e->d_name);
    closedir(dir);
    bool ok = true;
    for (const std::string& name : names)
        if (name != "." && name != "..") ok = removeTree(path + "/" + name) && ok;
    return ok && rmdir(path.c_str()) == 0;
}
void syncDirectory(const std::string& path)
{
    int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return;
    fsync(fd);
    close(fd);
}
// New contents have to be on the disk before the journal says that they are.
static bool syncTree(const std::string& path)
{
    struct stat st;
    if (lstat(path.c_str(), &st) < 0) return false;
    if (S_ISDIR(st.st_mode)) {
        std::vector<base::DirEntry> entries;
        if (!base::listDir(path, &entries, true)) return false;
        for (const base::DirEntry& e : entries)
            if (!syncTree(e.path(path))) return false;
        syncDirectory(path);
        return true;
    }
    if (!S_ISREG(st.st_mode)) return true;
    int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    bool ok = fd >= 0 && fsync(fd) == 0;
    if (fd >= 0) close(fd);
    return ok;
}
std::string fileHash(const std::string& path)
{
    uint8_t hash[32];
    return tls_sha256_file(path.c_str(), hash) ? base::hex(hash, 32) : "";
}

static bool moveTo(const std::string& from, const std::string& to, std::string* error)
{
    step("rename");
    if (rename(from.c_str(), to.c_str()) < 0) return set(error, errnoText(to));
    syncDirectory(base::pathParent(to));
    syncDirectory(base::pathParent(from));
    return true;
}

// --- Commands: /Library/Commands/<name> -> relative path -------------------------------
static std::string linkTarget(const Operation& op, const Command& c)
{
    return (base::startsWith(op.target, "/Applications/") ? "../.." + op.target
                                                          : "../Packages/" + op.id) + "/" + c.path;
}
static bool setLinks(const Operation& op, const std::vector<Command>& remove,
                     const std::vector<Command>& create, std::string* error)
{
    std::string directory = rootPath(kCommands);
    if (!create.empty() && !base::makeDirs(directory)) return set(error, errnoText(directory));
    for (const Command& c : remove) {
        if (std::any_of(create.begin(), create.end(), [&](const Command& n) { return n.name == c.name; }))
            continue;
        std::string path = directory + "/" + c.name;
        struct stat st;
        step("unlink command");
        if (lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode)) unlink(path.c_str());
    }
    for (const Command& c : create) {
        std::string path = directory + "/" + c.name, fresh = directory + "/." + c.name + ".new";
        unlink(fresh.c_str());
        step("link command");
        if (symlink(linkTarget(op, c).c_str(), fresh.c_str()) < 0 ||
            rename(fresh.c_str(), path.c_str()) < 0)
            return set(error, errnoText(path));
    }
    if (!create.empty() || !remove.empty()) syncDirectory(directory);
    return true;
}

static bool writeRecord(const std::string& id, const Json& record, std::string* error)
{
    std::string path = rootPath(kDatabase) + "/" + id + ".json";
    step("database");
    if (record.isNull()) {
        if (unlink(path.c_str()) < 0 && errno != ENOENT) return set(error, errnoText(path));
        syncDirectory(rootPath(kDatabase));
        return true;
    }
    return base::writeFile(path, record.dump(true)) || set(error, errnoText(path));
}

// --- Transaction -----------------------------------------------------------------------
std::string Transaction::staging(const std::string& id) const
{
    return rootPath(kStaging) + "/" + id;
}
static std::string stage(const Operation& op) { return rootPath(kStaging) + "/" + op.id; }
static std::string previous(const Operation& op) { return rootPath(kPrevious) + "/" + op.id; }

bool Transaction::lock(std::string* error)
{
    std::string root = rootPath(kRoot), lock = rootPath(kLock);
    if (!base::makeDirs(root)) return set(error, errnoText(root));
    lock_ = open(lock.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock_ < 0) return set(error, errnoText(lock));
    for (int tries = 0; flock(lock_, LOCK_EX | LOCK_NB) < 0; tries++) {
        if (tries == 30) return set(error, "another installation is running");
        usleep(100000);
    }
    return true;
}

bool Transaction::begin(std::string* error)
{
    std::string what;
    if (!lock(error)) return false;
    if (!recover(&what, error)) return false;
    if (!what.empty()) base::logInfo("%s", what.c_str());
    std::string staging = rootPath(kStaging);
    if (!base::makeDirs(rootPath(kDatabase)) || !base::makeDirs(rootPath(kPrevious), 0700) ||
        !base::makeDirs(rootPath(kCache)) || !base::makeDirs(staging, 0700))
        return set(error, errnoText(staging));
    return true;
}

Transaction::~Transaction()
{
    if (lock_ < 0) return;
    if (!committed_ && !lexists(rootPath(kJournal))) removeTree(rootPath(kStaging));
    close(lock_);
}

bool Transaction::apply(const Operation& op, std::string* error)
{
    std::string s = stage(op), target = rootPath(op.target), slot = s + "/slot";
    if (op.kind == Operation::Remove) {
        if (!setLinks(op, op.oldCommands, {}, error)) return false;
        if (lexists(target) && !moveTo(target, s + "/removed", error)) return false;
        return writeRecord(op.id, Json(), error);
    }
    std::string files = s + "/files";
    if (op.kind == Operation::Rollback) {
        if (lexists(slot) && !lexists(s + "/incoming") && !moveTo(previous(op), s + "/incoming", error))
            return false;
        files = s + "/incoming/files";
    }
    if (lexists(files)) {               // otherwise already done
        if (lexists(target)) {
            if (!lexists(slot)) return set(error, target + ": exists already");
            if (!moveTo(target, slot + "/files", error)) return false;
        }
        if (!base::makeDirs(base::pathParent(target))) return set(error, errnoText(target));
        if (!moveTo(files, target, error)) return false;
    }
    return setLinks(op, op.oldCommands, op.commands, error) && writeRecord(op.id, op.record, error);
}

// Takes back whatever apply() did, also when it stopped in the middle.
void Transaction::undo(const Operation& op)
{
    std::string s = stage(op), target = rootPath(op.target), slot = s + "/slot", problem;
    if (op.kind == Operation::Remove) {
        if (lexists(s + "/removed")) moveTo(s + "/removed", target, &problem);
        setLinks(op, {}, op.oldCommands, &problem);
    } else {
        bool rollback = op.kind == Operation::Rollback;
        std::string files = s + (rollback ? "/incoming/files" : "/files");
        if (!rollback || lexists(s + "/incoming")) {
            if (!lexists(files) && lexists(target)) moveTo(target, files, &problem);
            if (lexists(slot + "/files")) moveTo(slot + "/files", target, &problem);
            if (rollback) moveTo(s + "/incoming", previous(op), &problem);
        }
        setLinks(op, op.commands, op.oldCommands, &problem);
    }
    writeRecord(op.id, op.oldRecord, &problem);
    if (!problem.empty()) base::logError("undoing %s: %s", op.id.c_str(), problem.c_str());
}

bool Transaction::complete(const std::vector<Operation>& operations, std::string* error)
{
    std::string journal = rootPath(kJournal);
    bool ok = true;
    for (size_t i = 0; i < operations.size() && ok; i++) {
        ok = apply(operations[i], error);
        if (!ok)
            for (size_t k = i + 1; k--;) undo(operations[k]);
    }
    for (const Operation& op : operations) {
        if (!ok) break;
        std::string slot = stage(op) + "/slot", ignored;
        bool same = op.record["manifest"]["version"].asString() ==
                    op.oldRecord["manifest"]["version"].asString();
        if (op.kind == Operation::Remove) {
            step("forget previous");
            removeTree(previous(op));
        } else if (lexists(slot) && !same) {        // the replaced version, for "rollback"
            step("replace previous");
            removeTree(previous(op));
            moveTo(slot, previous(op), &ignored);
        }
    }
    step("end");
    if (unlink(journal.c_str()) < 0 && errno != ENOENT) return set(error, errnoText(journal));
    syncDirectory(rootPath(kRoot));
    step("clean");
    removeTree(rootPath(kStaging));
    return ok;
}

static Json commandsJson(const std::vector<Command>& commands)
{
    Json j = Json::object();
    for (const Command& c : commands) j.set(c.name, c.path);
    return j;
}

bool Transaction::commit(std::string* error)
{
    std::vector<Json> list;
    for (const Operation& op : operations) {
        list.push_back(Json::object({{"kind", static_cast<int>(op.kind)}, {"id", op.id},
                                     {"target", op.target}, {"record", op.record},
                                     {"oldRecord", op.oldRecord}, {"commands", commandsJson(op.commands)},
                                     {"oldCommands", commandsJson(op.oldCommands)}}));
        if (op.kind != Operation::Remove && !syncTree(staging(op.id)))
            return set(error, errnoText(staging(op.id)));
        if (op.kind == Operation::Remove && !base::makeDirs(staging(op.id), 0700))
            return set(error, errnoText(staging(op.id)));
    }
    syncDirectory(rootPath(kStaging));
    std::string journal = rootPath(kJournal);
    step("journal");
    if (!base::writeFile(journal, Json::object({{"operations", Json::array(std::move(list))}}).dump(), 0600))
        return set(error, errnoText(journal));
    committed_ = true;
    return complete(operations, error);
}

bool Transaction::readJournal(std::vector<Operation>* out, std::string* error)
{
    std::string text, journal = rootPath(kJournal);
    Json j;
    if (!base::readFile(journal, &text, 256u << 20)) return set(error, errnoText(journal));
    if (!Json::parse(text, &j, error)) return false;
    for (const Json& o : j["operations"].items()) {
        Operation op;
        op.kind = static_cast<Operation::Kind>(o["kind"].asInt());
        op.id = o["id"].asString();
        op.target = o["target"].asString();
        op.record = o["record"];
        op.oldRecord = o["oldRecord"];
        for (const auto& [name, path] : o["commands"].members()) op.commands.push_back({name, path.asString()});
        for (const auto& [name, path] : o["oldCommands"].members())
            op.oldCommands.push_back({name, path.asString()});
        if (!validId(op.id) || op.kind < Operation::Install || op.kind > Operation::Rollback ||
            (op.target != std::string(kRoot) + "/" + op.id &&
             op.target != "/Applications/" + op.id + ".miniapp"))
            return set(error, "invalid operation");
        out->push_back(std::move(op));
    }
    return !out->empty() || set(error, "no operations");
}

bool Transaction::recover(std::string* what, std::string* error)
{
    std::string journal = rootPath(kJournal), problem;
    what->clear();
    if (!lexists(journal)) {
        // Never committed: nothing outside the staging directory was changed.
        if (lexists(rootPath(kStaging))) {
            removeTree(rootPath(kStaging));
            *what = "removed an unfinished installation";
        }
        return true;
    }
    std::vector<Operation> operations;
    if (!readJournal(&operations, &problem)) {
        rename(journal.c_str(), (journal + ".broken").c_str());
        return set(error, "the installation journal is damaged (" + problem + ")");
    }
    std::string names;
    for (const Operation& op : operations) names += (names.empty() ? "" : ", ") + op.id;
    if (complete(operations, &problem)) *what = "completed an interrupted transaction: " + names;
    else *what = "undid an interrupted transaction (" + names + "): " + problem;
    return true;
}

}  // namespace pkg
