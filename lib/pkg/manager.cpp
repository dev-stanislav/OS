// The operations of minipkg.
#include "solver.h"

#include <archive/archive.h>
#include <base/system.h>

#include <algorithm>
#include <cerrno>
#include <ctime>

#include <sys/stat.h>
#include <unistd.h>

namespace pkg {

using base::Json;
using base::rootPath;

const char* changeText(Change::Kind kind)
{
    switch (kind) {
    case Change::Install: return "install";
    case Change::Upgrade: return "upgrade";
    case Change::Downgrade: return "downgrade";
    case Change::Reinstall: return "reinstall";
    default: return "remove";
    }
}

Manager::Manager() = default;

bool Manager::canModify() const
{
    std::string root = rootPath(kRoot);
    return access(base::isDirectory(root) ? root.c_str() : base::pathParent(root).c_str(), W_OK) == 0;
}
static bool needRoot(const Manager& m, std::string* error)
{
    return m.canModify() || set(error, "only the administrator (root) can change packages");
}

// --- Database ------------------------------------------------------------------------
bool loadRecord(const std::string& path, Installed* out, std::string* error)
{
    std::string text, why;
    Json j;
    *out = Installed();
    if (!base::readFile(path, &text, 32u << 20)) return set(error, errnoText(path));
    if (!Json::parse(text, &j, &why) || !parseManifest(j["manifest"], true, &out->manifest, &why))
        return set(error, path + ": " + why);
    out->installedAt = j["installedAt"].asInt();
    out->source = j["source"].asString();
    out->trust = j["trust"].asString();
    out->keyName = j["keyName"].asString();
    out->requested = j["requested"].asBool(true);
    out->path = rootPath(installPath(out->manifest));
    return true;
}
static Json recordJson(const Installed& i)
{
    return Json::object({{"manifest", i.manifest.json}, {"installedAt", i.installedAt},
                         {"source", i.source}, {"trust", i.trust}, {"keyName", i.keyName},
                         {"requested", i.requested}});
}
static std::string recordPath(const std::string& id) { return rootPath(kDatabase) + "/" + id + ".json"; }

bool Manager::find(const std::string& id, Installed* out) const
{
    if (!validId(id) || !loadRecord(recordPath(id), out, nullptr) || out->manifest.id != id) return false;
    Installed old;
    if (loadRecord(rootPath(kPrevious) + "/" + id + "/record.json", &old, nullptr))
        out->previousVersion = old.manifest.version;
    return true;
}
std::vector<Installed> Manager::installed() const
{
    std::vector<Installed> list;
    std::vector<base::DirEntry> entries;
    base::listDir(rootPath(kDatabase), &entries);
    for (const base::DirEntry& e : entries) {
        Installed i;
        if (!base::endsWith(e.name, ".json")) continue;
        if (find(e.name.substr(0, e.name.size() - 5), &i)) list.push_back(std::move(i));
        else base::logError("%s/%s: damaged record", kDatabase, e.name.c_str());
    }
    std::sort(list.begin(), list.end(),
              [](const Installed& a, const Installed& b) { return a.manifest.id < b.manifest.id; });
    return list;
}
std::vector<std::string> Manager::requiredBy(const std::string& id) const
{
    std::vector<std::string> list;
    for (const Installed& i : installed())
        for (const Dependency& d : i.manifest.dependencies)
            if (d.id == id) list.push_back(i.manifest.id);
    return list;
}
std::vector<Change> Manager::updates() const
{
    std::vector<Change> list;
    for (const Installed& i : installed()) {
        Available a;
        if (!newest(i.manifest.id, &a) ||
            compare(a.manifest.parsedVersion, i.manifest.parsedVersion) <= 0)
            continue;
        list.push_back({Change::Upgrade, i.manifest.id, a.manifest.name, i.manifest.version,
                        a.manifest.version, a.size, a.manifest.installedSize, false, "signed"});
    }
    return list;
}

// --- Installing --------------------------------------------------------------------------
// Unpacks into the staging directory and checks every file against the manifest.
static bool stagePackage(const Package& p, const std::string& directory, const Options& options,
                         std::string* error)
{
    Event event{"unpack", p.manifest.id, 0, p.manifest.installedSize};
    archive::ExtractOptions x;
    x.only = {"Payload"};
    x.symlinks = false;
    x.onProgress = [&](const archive::Progress& progress) {
        event.done = progress.bytesDone;
        return !options.onProgress || options.onProgress(event);
    };
    std::string unpacked = directory + "/unpack", files = directory + "/files";
    if (!removeTree(directory) || !base::makeDirs(directory, 0700)) return set(error, errnoText(directory));
    if (!archive::extract(*p.reader, unpacked, x, error)) return false;
    event.stage = "verify";
    event.done = 0;
    for (const PackageFile& f : p.manifest.files) {
        std::string path = unpacked + "/Payload/" + f.path;
        if (chmod(path.c_str(), f.mode) < 0) return set(error, errnoText(path));
        if (fileHash(path) != f.sha256)
            return set(error, p.path + ": " + f.path + " was modified, the package is refused");
        event.done += f.size;
        if (options.onProgress && !options.onProgress(event)) return set(error, "cancelled");
    }
    if (p.manifest.type == "app") {
        std::string text;
        Json app;
        if (!base::readFile(unpacked + "/Payload/app.json", &text, 1 << 20) || !Json::parse(text, &app) ||
            app["id"].asString() != p.manifest.id)
            return set(error, p.path + ": app.json does not belong to this package");
        std::string program = app["executable"].asString(p.manifest.id);
        if (std::none_of(p.manifest.files.begin(), p.manifest.files.end(), [&](const PackageFile& f) {
                return f.path == program && f.mode == 0755; }))
            return set(error, p.path + ": the program " + program + " is missing");
    }
    if (rename((unpacked + "/Payload").c_str(), files.c_str()) < 0 || !removeTree(unpacked) ||
        chmod(files.c_str(), 0755) < 0)
        return set(error, errnoText(files));
    return true;
}

// Prepares the slot that will keep the replaced version.
static bool prepareSlot(const Transaction& tx, const std::string& id, const Json& record,
                        std::string* error)
{
    std::string slot = tx.staging(id) + "/slot";
    return (base::makeDirs(slot, 0700) && base::writeFile(slot + "/record.json", record.dump())) ||
           set(error, errnoText(slot));
}

// Commands must not hide each other or those of the system.
static bool checkCommands(const std::vector<Operation>& operations, const std::vector<Installed>& installed,
                          std::string* error)
{
    std::map<std::string, std::string> owner;
    for (const Installed& i : installed) {
        if (std::any_of(operations.begin(), operations.end(),
                        [&](const Operation& op) { return op.id == i.manifest.id; }))
            continue;
        for (const Command& c : i.manifest.commands) owner[c.name] = i.manifest.id;
    }
    for (const Operation& op : operations)
        for (const Command& c : op.commands) {
            auto [other, fresh] = owner.emplace(c.name, op.id);
            if (!fresh)
                return set(error, op.id + ": the command " + c.name + " belongs to " + other->second);
            if (lexists(rootPath("/System/Commands/" + c.name)))
                return set(error, op.id + ": the command " + c.name + " belongs to the system");
        }
    return true;
}

static bool suitable(const Manifest& m, std::string* error)
{
    Version minimum, system;
    Version::parse(m.minimumSystem, &minimum);
    Version::parse(systemVersion(), &system);
    if (m.architecture != "any" && m.architecture != systemArchitecture())
        return set(error, m.id + ": is made for " + m.architecture + ", not " + systemArchitecture());
    if (compare(minimum, system) > 0)
        return set(error, m.id + ": needs MiniOS " + m.minimumSystem + " or newer");
    return true;
}

bool Manager::perform(std::vector<Package>& files, std::vector<Request>& requests, bool skipMisfits,
                      const Options& options, std::vector<Change>* changes, std::string* error)
{
    std::vector<Installed> now = installed();
    Transaction tx;
    changes->clear();
    if (!options.dryRun) {
        if (!needRoot(*this, error) || !tx.begin(error)) return false;
        now = installed();              // the recovery may have changed something
    }
    Solver solver;
    solver.installed = &now;
    solver.available = &available_;
    solver.files = &files;
    solver.allowDowngrade = options.allowDowngrade;
    if (!solver.solve(requests, error)) {
        if (!skipMisfits) return false;
        // Keep what works together with everything before it.
        std::vector<Request> good;
        for (const Request& r : requests) {
            std::string why;
            good.push_back(r);
            if (solver.solve(good, &why)) continue;
            good.pop_back();
            warnings_.push_back(r.id + " is not upgraded: " + why);
        }
        if (!solver.solve(good, error)) return false;
    }

    auto current = [&](const std::string& id) -> const Installed* {
        for (const Installed& i : now)
            if (i.manifest.id == id) return &i;
        return nullptr;
    };
    std::vector<std::string> order;
    for (const std::string& id : solver.order()) {
        const Choice& c = solver.chosen[id];
        if (c.source == Choice::Keep) {
            // "install x" for something that came as a dependency: keep it from now on.
            Installed i = *current(id);
            if (!c.automatic && !i.requested && !options.dryRun && !skipMisfits) {
                i.requested = true;
                base::writeFile(recordPath(id), recordJson(i).dump(true));
            }
            continue;
        }
        const Manifest& m = *c.manifest;
        const Installed* old = current(id);
        if (!suitable(m, error)) return false;
        Change change;
        change.id = id;
        change.name = m.name;
        change.to = m.version;
        change.automatic = c.automatic;
        change.installedSize = m.installedSize;
        change.download = c.source == Choice::Repository ? available_[c.index].size : 0;
        change.trust = c.source == Choice::File ? trustText(files[c.index].trust) : "signed";
        if (old) {
            int direction = compare(m.parsedVersion, old->manifest.parsedVersion);
            change.from = old->manifest.version;
            change.kind = direction > 0 ? Change::Upgrade : direction < 0 ? Change::Downgrade : Change::Reinstall;
            if (direction < 0 && !options.allowDowngrade)
                return set(error, id + ": the newer version " + change.from + " is installed");
            if (installPath(old->manifest) != installPath(m))
                return set(error, id + ": became another type of package; remove it first");
        } else if (lexists(rootPath(installPath(m)))) {
            return set(error, installPath(m) + " exists already and does not belong to a package");
        }
        changes->push_back(change);
        order.push_back(id);
    }
    if (options.dryRun || order.empty()) return true;

    for (size_t n = 0; n < order.size(); n++) {
        const std::string& id = order[n];
        const Choice& c = solver.chosen[id];
        Package fetched;
        const Package* p = &fetched;
        if (c.source == Choice::File) {
            p = &files[c.index];
        } else {
            const Available& a = available_[c.index];
            std::string path;
            if (!obtain(a, options, &path, error) || !openPackage(path, &fetched, error)) return false;
            if (fetched.trust != Trust::Trusted)
                return set(error, id + ": the package is refused: " + trustText(fetched.trust));
            if (fetched.manifest.id != id || fetched.manifest.version != a.manifest.version ||
                fetched.manifest.type != a.manifest.type)
                return set(error, id + ": the package differs from the index of " + a.repository);
            if (!suitable(fetched.manifest, error)) return false;
        }
        const Installed* old = current(id);
        Installed record;
        record.manifest = p->manifest;
        record.installedAt = static_cast<int64_t>(time(nullptr));
        record.source = c.source == Choice::File ? "file" : available_[c.index].repository;
        record.trust = trustText(p->trust);
        record.keyName = p->keyName;
        record.requested = old ? old->requested || !c.automatic : !c.automatic;
        Operation op;
        op.id = id;
        op.target = installPath(p->manifest);
        op.record = recordJson(record);
        op.commands = p->manifest.commands;
        if (!stagePackage(*p, tx.staging(id), options, error)) return false;
        if (old) {
            op.oldRecord = recordJson(*old);
            op.oldCommands = old->manifest.commands;
            if (!prepareSlot(tx, id, op.oldRecord, error)) return false;
        }
        tx.operations.push_back(std::move(op));
    }
    if (!checkCommands(tx.operations, now, error)) return false;
    if (options.onProgress && !options.onProgress({"install", order.back(), 0, 0})) return set(error, "cancelled");
    return tx.commit(error);
}

bool Manager::install(const std::vector<std::string>& what, const Options& options,
                      std::vector<Change>* changes, std::string* error)
{
    std::vector<Package> files;
    std::vector<Request> requests;
    load(options.refresh);
    for (const std::string& item : what) {
        Request r;
        r.newest = true;
        if (item.find('/') != std::string::npos || base::endsWith(item, ".mpk")) {
            Package p;
            if (!openPackage(item, &p, error)) return false;
            if (p.trust != Trust::Trusted && !options.allowUnsigned)
                return set(error, item + ": refused, the package is " +
                           (p.trust == Trust::BadSignature ? "damaged or forged (wrong signature)"
                                                           : trustText(p.trust)));
            r.id = p.manifest.id;
            for (const Package& other : files)
                if (other.manifest.id == r.id) return set(error, r.id + ": was given twice");
            files.push_back(std::move(p));
        } else {
            size_t at = item.find('@');
            r.id = item.substr(0, at);
            if (!validId(r.id) || (at != std::string::npos && !Range::parse(item.substr(at + 1), &r.range)))
                return set(error, item + ": expected a package name, name@version or a .mpk file");
        }
        requests.push_back(r);
    }
    for (const Request& r : requests) {         // a file may be a pre-release
        for (const Package& p : files)
            if (p.manifest.id == r.id)
                Range::parse("=" + p.manifest.version, const_cast<Range*>(&r.range));
    }
    return perform(files, requests, false, options, changes, error);
}

bool Manager::upgrade(const std::vector<std::string>& ids, const Options& options,
                      std::vector<Change>* changes, std::string* error)
{
    std::vector<Package> files;
    std::vector<Request> requests;
    load(options.refresh);
    for (const std::string& id : ids) {
        Installed i;
        if (!find(id, &i)) return set(error, id + ": is not installed");
        requests.push_back({id, Range(), "", true});
    }
    if (ids.empty())
        for (const Installed& i : installed()) requests.push_back({i.manifest.id, Range(), "", true});
    for (Request& r : requests) {
        Installed i;                    // somebody using a pre-release may keep it
        if (find(r.id, &i) && !i.manifest.parsedVersion.prerelease.empty())
            Range::parse(">=" + i.manifest.version, &r.range);
    }
    return perform(files, requests, ids.empty(), options, changes, error);
}

bool Manager::remove(const std::vector<std::string>& ids, const Options& options,
                     std::vector<Change>* changes, std::string* error)
{
    Transaction tx;
    changes->clear();
    if (!options.dryRun && (!needRoot(*this, error) || !tx.begin(error))) return false;
    std::vector<Installed> now = installed();
    for (const std::string& id : ids) {
        auto found = std::find_if(now.begin(), now.end(), [&](const Installed& i) { return i.manifest.id == id; });
        if (found == now.end()) return set(error, id + ": is not installed");
        if (std::any_of(changes->begin(), changes->end(), [&](const Change& c) { return c.id == id; })) continue;
        for (const Installed& other : now) {
            if (std::find(ids.begin(), ids.end(), other.manifest.id) != ids.end()) continue;
            for (const Dependency& d : other.manifest.dependencies)
                if (d.id == id)
                    return set(error, id + ": is needed by " + other.manifest.id + " " + other.manifest.version);
        }
        Change change;
        change.kind = Change::Remove;
        change.id = id;
        change.name = found->manifest.name;
        change.from = found->manifest.version;
        change.installedSize = found->manifest.installedSize;
        change.trust = found->trust;
        changes->push_back(change);
        Operation op;
        op.kind = Operation::Remove;
        op.id = id;
        op.target = installPath(found->manifest);
        op.oldRecord = recordJson(*found);
        op.oldCommands = found->manifest.commands;
        tx.operations.push_back(std::move(op));
    }
    if (options.dryRun || tx.operations.empty()) return true;
    if (options.onProgress && !options.onProgress({"remove", ids[0], 0, 0})) return set(error, "cancelled");
    return tx.commit(error);
}

// Compares the files in `directory` with the manifest.
static void compareFiles(const Manifest& m, const std::string& directory, std::vector<std::string>* problems)
{
    std::map<std::string, const PackageFile*> expected;
    for (const PackageFile& f : m.files) expected[f.path] = &f;
    std::function<void(const std::string&, const std::string&)> walk = [&](const std::string& path,
                                                                           const std::string& prefix) {
        std::vector<base::DirEntry> entries;
        if (!base::listDir(path, &entries, true)) {
            problems->push_back(errnoText(path));
            return;
        }
        for (const base::DirEntry& e : entries) {
            std::string name = prefix + e.name, full = e.path(path);
            if (S_ISDIR(e.st.st_mode)) {
                walk(full, name + "/");
                continue;
            }
            auto f = expected.find(name);
            if (f == expected.end()) {
                problems->push_back(name + ": does not belong to the package");
                continue;
            }
            if (!S_ISREG(e.st.st_mode)) problems->push_back(name + ": is not a regular file");
            else if (static_cast<uint64_t>(e.st.st_size) != f->second->size || fileHash(full) != f->second->sha256)
                problems->push_back(name + ": contents were changed");
            else if ((e.st.st_mode & 07777) != f->second->mode)
                problems->push_back(name + ": permissions were changed");
            expected.erase(f);
        }
    };
    walk(directory, "");
    for (const auto& [name, f] : expected) problems->push_back(name + ": is missing");
}

bool Manager::rollback(const std::string& id, const Options& options, std::vector<Change>* changes,
                       std::string* error)
{
    Transaction tx;
    changes->clear();
    if (!options.dryRun && (!needRoot(*this, error) || !tx.begin(error))) return false;
    std::vector<Installed> now = installed();
    Installed old, current;
    std::string slot = rootPath(kPrevious) + "/" + id;
    if (!find(id, &current)) return set(error, id + ": is not installed");
    if (!lexists(slot + "/record.json")) return set(error, id + ": there is no previous version");
    if (!loadRecord(slot + "/record.json", &old, error)) return false;
    if (old.manifest.id != id || installPath(old.manifest) != installPath(current.manifest))
        return set(error, id + ": the previous version is damaged");
    std::vector<std::string> problems;
    compareFiles(old.manifest, slot + "/files", &problems);
    if (!problems.empty()) return set(error, id + ": the previous version is damaged: " + problems[0]);
    for (const Installed& i : now)
        for (const Dependency& d : i.manifest.dependencies)
            if (d.id == id && i.manifest.id != id && !d.range.matches(old.manifest.parsedVersion))
                return set(error, i.manifest.id + " " + i.manifest.version + " needs " + id + " " +
                           d.range.str() + ", not " + old.manifest.version);
    for (const Dependency& d : old.manifest.dependencies)
        if (std::none_of(now.begin(), now.end(), [&](const Installed& i) {
                return i.manifest.id == d.id && d.range.matches(i.manifest.parsedVersion); }))
            return set(error, id + " " + old.manifest.version + " needs " + d.id + " " + d.range.str());

    Change change;
    change.id = id;
    change.name = old.manifest.name;
    change.from = current.manifest.version;
    change.to = old.manifest.version;
    change.kind = compare(old.manifest.parsedVersion, current.manifest.parsedVersion) < 0 ? Change::Downgrade
                                                                                         : Change::Upgrade;
    change.installedSize = old.manifest.installedSize;
    change.trust = old.trust;
    changes->push_back(change);
    if (options.dryRun) return true;
    old.requested = current.requested;
    Operation op;
    op.kind = Operation::Rollback;
    op.id = id;
    op.target = installPath(old.manifest);
    op.record = recordJson(old);
    op.oldRecord = recordJson(current);
    op.commands = old.manifest.commands;
    op.oldCommands = current.manifest.commands;
    if (!prepareSlot(tx, id, op.oldRecord, error)) return false;
    tx.operations.push_back(std::move(op));
    return checkCommands(tx.operations, now, error) && tx.commit(error);
}

bool Manager::verify(const std::string& id, std::vector<std::string>* problems, std::string* error) const
{
    Installed i;
    problems->clear();
    if (!find(id, &i)) return set(error, id + ": is not installed");
    compareFiles(i.manifest, i.path, problems);
    for (const Command& c : i.manifest.commands) {
        struct stat a, b;
        if (stat((rootPath(kCommands) + "/" + c.name).c_str(), &a) < 0 ||
            stat((i.path + "/" + c.path).c_str(), &b) < 0 || a.st_ino != b.st_ino || a.st_dev != b.st_dev)
            problems->push_back("command " + c.name + ": the link is missing or wrong");
    }
    std::vector<Installed> now = installed();
    for (const Dependency& d : i.manifest.dependencies)
        if (std::none_of(now.begin(), now.end(), [&](const Installed& other) {
                return other.manifest.id == d.id && d.range.matches(other.manifest.parsedVersion); }))
            problems->push_back("needs " + d.id + " " + d.range.str());
    return true;
}

bool Manager::recover(std::string* what, std::string* error)
{
    what->clear();
    if (!lexists(rootPath(kJournal)) && !lexists(rootPath(kStaging))) return true;
    Transaction tx;
    return needRoot(*this, error) && tx.lock(error) && Transaction::recover(what, error);
}

static uint64_t sizeOf(const std::string& path)
{
    struct stat st;
    std::vector<base::DirEntry> entries;
    if (lstat(path.c_str(), &st) < 0) return 0;
    if (!S_ISDIR(st.st_mode)) return st.st_size > 0 ? static_cast<uint64_t>(st.st_size) : 0;
    uint64_t size = 0;
    if (base::listDir(path, &entries, true))
        for (const base::DirEntry& e : entries) size += sizeOf(e.path(path));
    return size;
}
uint64_t Manager::clean(std::string* error)
{
    Transaction tx;
    if (!needRoot(*this, error) || !tx.begin(error)) return 0;
    uint64_t freed = 0;
    std::vector<base::DirEntry> entries;
    std::string cache = rootPath(kCache);
    std::vector<std::string> keep;
    for (const Repository& r : repositories()) keep.push_back("index-" + base::percentEncode(r.name, ""));
    base::listDir(cache, &entries, true);
    for (const base::DirEntry& e : entries) {
        if (std::find(keep.begin(), keep.end(), e.name) != keep.end()) continue;
        uint64_t size = sizeOf(e.path(cache));
        if (removeTree(e.path(cache))) freed += size;
    }
    return freed;
}

}  // namespace pkg
