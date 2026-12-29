#include <wincompat/install.h>
#include <base/files.h>
#include <base/strings.h>
#include <archive/archive.h>
#include <tls/tls.h>
#include "../engine.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

namespace wincompat
{
namespace
{
constexpr const char* tag = ".winexe";
constexpr const char* signature = "MiniOS Windows package 1\n";

bool reject(string& error, const string& reason)
{
    error = reason;
    return false;
}

bool ordinary(const string& path, bool directory)
{
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return false;
    return directory ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode);
}

bool marked(const string& folder)
{
    string file = base::pathJoin(folder, tag);
    string data;
    return ordinary(folder, true) && ordinary(file, false) && base::readFile(file, &data, 256) && data == signature;
}

bool validName(const string& path)
{
    if (path.empty() || path.size() > 240 || path.front() == '/' || path.back() == '/') return false;
    unsigned depth = 0;
    for (size_t i = 0; i < path.size(); ++i) {
        if ((!i || path[i - 1] == '/') && path[i] == '.') return false;
        if (path[i] == '/' && ++depth > 12) return false;
    }
    string key = fileKey(path);
    for (auto& c : key) if (c == '\\') c = '/';
    return key == path;
}

bool executable(const string& name)
{
    auto leaf = base::lower(base::pathName(name));
    return base::pathExtension(leaf) == "exe" && !base::startsWith(leaf, "unins");
}

bool walk(const string& directory, const string& prefix, unsigned depth, unsigned& budget,
          const std::function<bool(const base::DirEntry&, const string&)>& visit)
{
    vector<base::DirEntry> entries;
    if (depth > 12 || !base::listDir(directory, &entries)) return false;
    for (const auto& entry : entries) {
        if (entry.link || (!S_ISREG(entry.st.st_mode) && !S_ISDIR(entry.st.st_mode))) continue;
        if (!budget) return false;
        --budget;
        string name = prefix + entry.name;
        if (!visit(entry, name)) return false;
        if (entry.directory && !walk(entry.path(directory), name + "/", depth + 1, budget, visit)) return false;
    }
    return true;
}
}

string installedFolder()
{
    return base::pathJoin(base::appDataDir("winexe"), "Installed");
}

vector<string> installedPrograms()
{
    vector<string> result;
    vector<base::DirEntry> entries;
    string home = installedFolder();
    if (!ordinary(home, true) || !base::listDir(home, &entries)) return result;
    for (const auto& d : entries) {
        string folder = d.path(home);
        if (d.link || !d.directory || !marked(folder)) continue;
        unsigned budget = MaxFiles;
        walk(folder, "", 0, budget, [&](const base::DirEntry& item, const string& name) {
            if (!item.directory && executable(name)) result.push_back(base::pathJoin(folder, name));
            return result.size() < 512;
        });
        if (result.size() >= 512) break;
    }
    return result;
}

string packageRoot(const string& program)
{
    auto home = installedFolder();
    string prefix = home + "/";
    if (!ordinary(home, true) || !base::startsWith(program, prefix) || base::pathNormalize(program) != program) return {};
    size_t cut = program.find('/', prefix.size());
    if (cut == string::npos || cut == prefix.size() || program[prefix.size()] == '.') return {};
    auto folder = program.substr(0, cut);
    if (!marked(folder) || !ordinary(program, false)) return {};
    for (auto p = cut; (p = program.find('/', p + 1)) != string::npos;)
        if (!ordinary(program.substr(0, p), true)) return {};
    return folder;
}

bool uninstall(const string& program, string& error)
{
    string folder = packageRoot(program);
    if (folder.empty()) return reject(error, "Select an installed Windows program");
    return base::moveToTrash({folder}, &error);
}

bool mountAssets(Runtime& runtime, const string& path, string& error)
{
    if (packageRoot(path).empty()) return true;
    const string folder = base::pathParent(path);
    unsigned budget = MaxFiles;
    bool ok = walk(folder, "", 0, budget, [&](const base::DirEntry& entry, const string& name) {
        if (!entry.directory && base::pathExtension(name) == "exe") return true;
        string bytes;
        if (!entry.directory && !base::readFile(base::pathJoin(folder, name), &bytes, MaxStorage)) return false;
        return runtime.mount(name, std::move(bytes), entry.directory);
    });
    if (!ok) error = runtime.error().empty() ? "Cannot load installed game files" : runtime.error();
    return ok;
}

bool Package::add(string name, string bytes, bool directory, string& error)
{
    for (char& c : name) if (c == '\\') c = '/';
    if (items.size() >= MaxFiles || bytes.size() > MaxStorage - total)
        return reject(error, "Package exceeds 512 entries or 32 MiB");
    if (!validName(name)) return reject(error, "Unsupported installation path: " + name.substr(0, 180));
    for (const auto& item : items) {
        if (fileEqual(item.name, name)) return reject(error, "Duplicate installation path: " + name);
    }
    if (!directory && executable(name)) {
        Runtime check;
        if (!check.load(bytes, {base::pathName(name)})) return reject(error, name + ": " + check.error());
        targets.push_back(name);
    }
    total += unsigned(bytes.size());
    items.push_back({std::move(name), std::move(bytes), directory});
    return true;
}

bool Package::finish(const string& path, string& error)
{
    if (targets.empty()) return reject(error, "This package has no native x86 or x64 program");
    title = base::pathStem(path);
    if (title.empty() || title.size() > 120 || !validName(title)) title = "Windows app";
    if (targets.size() == 1 && (base::lower(title) == "setup" || base::lower(title) == "install"))
        title = base::pathStem(targets[0]);
    if (!validName(title) || title.size() > 120 || title.find('/') != string::npos) title = "Windows app";
    return true;
}

bool Package::archive(const string& path, string& error)
{
    *this = {};
    error.clear();
    bool zip = base::pathExtension(path) == "zip";
    string source = path;
    if (!zip && ordinary(path + ".winzip", false)) source += ".winzip";
    if (!ordinary(source, false)) return false;
    // The ZIP reader also accepts a native self-extractor before the ZIP data.
    string why;
    auto reader = ::archive::Reader::open(source, &why, {MaxFiles, MaxStorage, 250, MaxStorage});
    if (!reader || reader->format() != ::archive::Format::Zip) {
        if (!zip && source == path) return false;
        return reject(error, why.empty() ? "Not a supported game package" : why);
    }
    const auto& all = reader->entries();
    bool converted = source != path;
    if (converted) {
        string digest, bytes;
        if (all.empty() || all.front().name != ".source-id" || !reader->read(0, &digest, 64, &why) ||
            !ordinary(path, false) || !base::readFile(path, &bytes, MaxFile))
            return reject(error, "Incomplete installer. Import the original EXE again.");
        uint8_t hash[32];
        tls_sha256(bytes.data(), bytes.size(), hash);
        if (digest != base::hex(hash, sizeof hash))
            return reject(error, "This installer changed. Import the new EXE again.");
    }
    for (size_t i = converted ? 1 : 0; i < all.size(); ++i) {
        const auto& item = all[i];
        if (item.type != ::archive::Entry::Directory && item.type != ::archive::Entry::File)
            return reject(error, "Only regular files and folders can be installed");
        string name;
        if (!::archive::safeName(item.name, &name, &why)) return reject(error, why);
        bool directory = item.type == ::archive::Entry::Directory;
        string data;
        if (!directory && !reader->read(i, &data, MaxStorage, &why)) return reject(error, why);
        if (!add(name, std::move(data), directory, error)) return false;
    }
    return finish(path, error);
}

bool Package::installer(const string& path, const Runtime& runtime, string& error)
{
    *this = {};
    if (runtime.state() != State::Exited || runtime.exitCode() || !runtime.hasPrograms())
        return reject(error, "The installer did not complete successfully");
    for (auto& f : runtime.files()) {
        if (f.removed || f.asset) continue;
        if (!add(f.name, f.bytes, f.directory, error)) return false;
    }
    return finish(path, error);
}

bool Package::install(string& directory, string& error) const
{
    if (targets.empty() || title.empty()) return reject(error, "Nothing to install");
    string root = installedFolder();
    if (!base::makeDirs(root, 0700) || !ordinary(root, true)) return reject(error, "Cannot open installation folder");
    string stage = root + "/.install-XXXXXX";
    if (!mkdtemp(stage.data())) return reject(error, "Cannot create a temporary installation folder");
    auto cancel = [&](const string& why) {
        base::FileOperation cleanup;
        cleanup.remove({stage});
        return reject(error, why);
    };
    for (const auto& item : items) {
        string dest = base::pathJoin(stage, item.name);
        if (!base::makeDirs(item.directory ? dest : base::pathParent(dest), 0700))
            return cancel("Could not create folder for " + item.name);
        if (item.directory) continue;
        string check;
        if (base::exists(dest) || !base::writeFile(dest, item.bytes, 0600) ||
            !base::readFile(dest, &check, MaxStorage) || check != item.bytes)
            return cancel("Cannot save or verify " + item.name);
    }
    if (!base::writeFile(base::pathJoin(stage, tag), signature, 0600)) return cancel("Cannot save package information");
    string target = base::pathJoin(root, base::uniqueName(root, title));
    struct stat st;
    if (!lstat(target.c_str(), &st) || errno != ENOENT || rename(stage.c_str(), target.c_str()) != 0)
        return cancel("Could not finish installing " + title);
    directory = std::move(target);
    return true;
}
}
