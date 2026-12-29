#include <base/files.h>
#include <base/json.h>
#include <base/strings.h>
#include <base/system.h>

#include <limits.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>

#include "internal.h"

namespace base {
namespace {

// ~/.Trash/.index.json: {"<name in the trash>": {"from": "<path>", "at": <time>}}.
// An entry is written before its item moves, so a crash can leave an entry
// without an item (ignored), but not an item without a memory of its origin.
const char kIndex[] = ".index.json";

bool isOwnFile(const std::string& name)
{
    return name == kIndex || name == ".lock" || startsWith(name, std::string(kIndex) + ".") ||
           startsWith(name, std::string(".") + kIndex);
}

Json readIndex()
{
    std::string text;
    Json index;
    if (!readFile(trashDir() + "/" + kIndex, &text, 32u << 20) || !Json::parse(text, &index) || !index.isObject())
        index = Json::object();
    return index;
}

bool writeIndex(Json index)
{
    // Forget what is long gone.  A recent entry may belong to a move under way.
    int64_t old = time(nullptr) - 3600;
    std::vector<std::string> gone;
    for (const Json::Member& m : index.members())
        if (m.second["at"].asInt() < old && !exists(trashDir() + "/" + m.first)) gone.push_back(m.first);
    for (const std::string& name : gone) index.erase(name);
    return writeFile(trashDir() + "/" + kIndex, index.dump(true), 0600);
}

bool prepareTrash(std::string* error)
{
    std::string dir = trashDir();
    if (!isDirectory(dir) && !makeDirs(dir, 0700)) {
        if (error) *error = format(tr("The Trash could not be opened. %s."), errorText(errno).c_str());
        return false;
    }
    return true;
}

std::string absolute(const std::string& path)
{
    char cwd[PATH_MAX];
    if (startsWith(path, "/") || !getcwd(cwd, sizeof(cwd))) return path;
    return pathJoin(cwd, path);
}

// The parent resolved, the item itself not: it may be a link.
std::string location(const std::string& path)
{
    char resolved[PATH_MAX];
    std::string parent = pathParent(path);
    return pathJoin(realpath(parent.c_str(), resolved) ? resolved : parent, pathName(path));
}

bool withLock(std::string* error, const std::function<bool()>& work)
{
    detail::FileLock lock(trashDir() + "/.lock");
    if (lock.held()) return work();
    if (error) *error = format(tr("The Trash could not be opened. %s."), errorText(errno).c_str());
    return false;
}

}  // namespace

std::string trashDir() { return homeDir() + "/.Trash"; }

bool moveToTrash(const std::vector<std::string>& paths, std::string* error,
                 std::vector<std::string>* moved)
{
    std::string trash = trashDir(), first;
    if (!prepareTrash(error)) return false;
    char resolved[PATH_MAX];
    std::string realTrash = realpath(trash.c_str(), resolved) ? resolved : trash;
    auto fail = [&](const std::string& text) {
        if (first.empty()) first = text;
    };
    for (const std::string& given : paths) {
        std::string path = pathNormalize(absolute(given)), name = pathName(path), chosen;
        std::string real = location(path);
        struct stat st;
        if (lstat(path.c_str(), &st) < 0) {
            fail(format(tr("“%s” could not be moved to the Trash. %s."), name.c_str(), errorText(errno).c_str()));
            continue;
        }
        if (startsWith(real + "/", realTrash + "/")) {
            fail(format(tr("“%s” is in the Trash already."), name.c_str()));
            continue;
        }
        if (real == "/" || (S_ISDIR(st.st_mode) && startsWith(realTrash + "/", real + "/"))) {
            fail(format(tr("“%s” contains the Trash and cannot be moved there."), name.c_str()));
            continue;
        }
        std::string problem;
        bool reserved = withLock(&problem, [&] {
            Json index = readIndex();
            chosen = isOwnFile(name) ? "Deleted " + name.substr(1) : name;
            // Free in the folder and in the index: another move may be under way.
            for (chosen = uniqueName(trash, chosen); index.has(chosen);) {
                auto [stem, extension] = detail::splitExtension(chosen);
                size_t space = stem.rfind(' ');
                int64_t number;
                if (space != std::string::npos && parseInt(stem.substr(space + 1), &number) && number > 1 && number < 99999)
                    stem.resize(space), number++;
                else
                    number = 2;
                chosen = uniqueName(trash, stem + format(" %d", static_cast<int>(number)) + extension);
            }
            Json entry = Json::object();
            entry.set("from", path);
            entry.set("at", static_cast<int64_t>(time(nullptr)));
            index.set(chosen, entry);
            if (writeIndex(index)) return true;
            problem = format(tr("The Trash could not be opened. %s."), errorText(errno).c_str());
            return false;
        });
        if (reserved && detail::moveItem(path, trash, chosen, &problem)) {
            if (moved) moved->push_back(chosen);
            continue;
        }
        fail(problem);
        if (reserved)
            withLock(nullptr, [&] {
                Json index = readIndex();
                index.erase(chosen);
                return writeIndex(index);
            });
    }
    if (error) *error = first;
    return first.empty();
}

std::vector<TrashItem> trashItems()
{
    std::vector<TrashItem> items;
    std::vector<DirEntry> entries;
    if (!listDir(trashDir(), &entries, true)) return items;
    Json index = readIndex();
    for (const DirEntry& e : entries) {
        if (isOwnFile(e.name) || (startsWith(e.name, ".copy-") && !index.has(e.name))) continue;
        const Json& known = index[e.name];
        items.push_back({e.name, known["from"].asString(), known["at"].asInt(e.st.st_ctime)});
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const TrashItem& a, const TrashItem& b) { return a.deletedAt > b.deletedAt; });
    return items;
}

bool restoreFromTrash(const std::string& name, std::string* error)
{
    auto fail = [&](const std::string& text) {
        if (error) *error = text;
        return false;
    };
    if (name.empty() || contains(name, "/") || name == "." || name == ".." || isOwnFile(name))
        return fail(tr("The item is not in the Trash."));
    std::string path = trashDir() + "/" + name, original;
    if (!exists(path)) return fail(tr("The item is not in the Trash."));
    original = readIndex()[name]["from"].asString();
    if (!startsWith(original, "/"))
        return fail(format(tr("It is not known where “%s” came from. Drag it to a folder instead."), name.c_str()));
    std::string directory = pathParent(original);
    if (!makeDirs(directory))
        return fail(format(tr("The folder “%s” could not be created. %s."), pathName(directory).c_str(),
                           errorText(errno).c_str()));
    if (!detail::moveItem(path, directory, uniqueName(directory, pathName(original)), error)) return false;
    withLock(nullptr, [&] {
        Json index = readIndex();
        index.erase(name);
        return writeIndex(index);
    });
    return true;
}

bool emptyTrash(std::string* error)
{
    std::vector<DirEntry> entries;
    if (!exists(trashDir())) return true;
    if (!listDir(trashDir(), &entries, true)) {
        if (error) *error = format(tr("The Trash could not be opened. %s."), errorText(errno).c_str());
        return false;
    }
    std::vector<std::string> paths;
    for (const DirEntry& e : entries)
        if (!isOwnFile(e.name)) paths.push_back(e.path(trashDir()));
    FileOperation op;
    bool ok = op.remove(paths);
    if (!ok && error) *error = op.error;
    withLock(nullptr, [&] {
        Json index = readIndex();
        for (const std::string& path : paths)
            if (!exists(path)) index.erase(pathName(path));
        return writeIndex(index);
    });
    return ok;
}

}  // namespace base
