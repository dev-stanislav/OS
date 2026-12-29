#include "engine.h"

namespace wincompat
{
bool fileEqual(string_view a, string_view b)
{
    if (a.size() != b.size()) return false;
    auto ascii = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + 32 : int(c); };
    for (size_t i = 0; i < a.size(); ++i) if (ascii(a[i]) != ascii(b[i])) return false;
    return true;
}

string fileParent(const string& path)
{
    size_t end = path.rfind('\\');
    return end == string::npos ? "." : path.substr(0, end);
}

// This is a virtual namespace, never an OS path. "." denotes C:\Programs.
// No drive-relative names, UNC paths, devices or alternate streams.
string fileKey(string path, const string& current)
{
    if (path.empty() || path.size() > 512) return {};
    for (char& c : path) if (c == '/') c = '\\';
    string result;
    if (path.size() >= 3 && (path[0] == 'C' || path[0] == 'c') && path[1] == ':' && path[2] == '\\') {
        path.erase(0, 3);
        auto pos = path.find('\\');
        string root = lower(path.substr(0, pos));
        if (root == "programs" || root == "program files" || root == "program files (x86)") {
            if (pos == string::npos) return ".";
            path.erase(0, pos + 1);
        } else if (!root.empty() && root != "games" && root != "temp" && root != "users") return {};
    } else {
        if (path[0] == '\\') return {};
        if (current != ".") result = current;
    }
    size_t start = 0;
    while (start < path.size()) {
        auto end = path.find('\\', start);
        if (end == string::npos) end = path.size();
        string part = path.substr(start, end - start);
        start = end + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (result.empty()) return {};
            result = fileParent(result);
            if (result == ".") result.clear();
            continue;
        }
        if (part.back() == ' ' || part.back() == '.') return {};
        for (unsigned char c : part)
            if (c < 32 || c == 127 || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
                c == '>' || c == '|') return {};
        if (!result.empty()) result += '\\';
        result += part;
        if (result.size() > 240) return {};
    }
    return result.empty() ? "." : result;
}

int Process::entry(const string& key) const
{
    if (key.empty()) return -1;
    for (size_t i = 0; i < files.size(); ++i)
        if (fileEqual(files[i].name, key)) return int(i);
    return -1;
}

int Process::findFile(const string& key) const
{
    int i = entry(key);
    return i >= 0 && !files[i].directory && !files[i].removed ? i : -1;
}

bool Process::isDirectory(const string& key) const
{
    if (key == ".") return true;
    int i = entry(key);
    return i >= 0 && files[i].directory && !files[i].removed;
}

int Process::newEntry(const string& key)
{
    int old = entry(key);
    if (old >= 0) {
        if (!files[old].removed) { lastError = 183; return -1; }
        files[old] = {key, {}};
        return old;
    }
    for (unsigned i = 0; i < files.size(); ++i) {
        if (!files[i].name.empty()) continue;
        files[i] = {key, {}};
        return int(i);
    }
    if (files.size() >= MaxFiles) { lastError = 112; return -1; }
    files.push_back({key, {}});
    return int(files.size() - 1);
}

bool Process::makeDirectory(const string& key, bool parents)
{
    if (key.empty()) { lastError = 123; return false; }
    if (isDirectory(key)) { lastError = 183; return parents; }
    string parent = fileParent(key);
    if (!isDirectory(parent)) {
        if (!parents) { lastError = 3; return false; }
        if (!makeDirectory(parent, true)) return false;
    }
    int id = newEntry(key);
    if (id < 0) return false;
    files[id].directory = true;
    modified = true;
    lastError = 0;
    return true;
}

bool Process::removeDirectory(const string& key)
{
    int i = entry(key);
    if (i < 0 || !isDirectory(key)) { lastError = 3; return false; }
    if (fileEqual(key, currentDirectory)) { lastError = 16; return false; }
    for (auto& f : files) {
        if (!f.removed && fileEqual(fileParent(f.name), key)) { lastError = 145; return false; }
    }
    files[i].removed = true;
    files[i].asset = false;
    modified = true;
    return true;
}

static string absolute(const string& key)
{
    return key.empty() || key == "." ? "C:\\Programs" : "C:\\Programs\\" + key;
}

bool Process::pathCall(const string& name, Word& result, unsigned& count)
{
    bool wide = name.back() == 'W';
    string_view fn(name);
    if (wide || name.back() == 'A') fn.remove_suffix(1);
    auto key = [&](unsigned i) { return fileKey(text(arg(i), wide, 513), currentDirectory); };
    auto call = [&](unsigned n, Word v) { count = n; result = v; return true; };
    auto error = [&](unsigned n, unsigned code, Word v = 0) { lastError = code; return call(n, v); };
    auto directory = [&](const string& path, unsigned n, unsigned capacity, Word buffer) {
        unsigned length = wide ? unsigned(encodeWide(path).size() / 2) : unsigned(path.size());
        if (capacity <= length) return call(n, length + 1);
        return call(n, putText(buffer, path, wide, capacity));
    };
    if (fn == "GetCurrentDirectory") return directory(absolute(currentDirectory), 2, unsigned(arg(0)), arg(1));
    if (fn == "SetCurrentDirectory") {
        auto path = key(0);
        if (!isDirectory(path)) return error(1, 3);
        currentDirectory = path == "." ? "" : path;
        return call(1, 1);
    }
    if (fn == "GetTempPath" || fn == "GetTempPath2") {
        if (!makeDirectory("Temp", true)) return call(2, 0);
        return directory(absolute("Temp") + "\\", 2, unsigned(arg(0)), arg(1));
    }
    if (fn == "GetFullPathName") {
        auto path = key(0);
        if (path.empty()) return error(4, 123);
        auto full = absolute(path);
        Word target = arg(2), part = arg(3);
        unsigned cap = unsigned(arg(1));
        directory(full, 4, cap, target);
        if (part && result < cap) {
            auto prefix = full.substr(0, full.rfind('\\') + 1);
            setPointer(part, target + (wide ? encodeWide(prefix).size() : prefix.size()));
        }
        return true;
    }
    if (fn == "GetFileAttributes" || fn == "GetFileAttributesEx") {
        bool ext = fn == "GetFileAttributesEx";
        string path = key(0);
        int i = findFile(path);
        if (i < 0 && !isDirectory(path)) return error(ext ? 3 : 1, 2, ext ? 0 : 0xffffffff);
        unsigned attrs = i < 0 ? 0x10 : 0x80;
        if (!ext) return call(1, attrs);
        if (arg(1)) return error(3, 87);
        Word out = arg(2);
        if (auto* dest = span(out, 36, Write)) memset(dest, 0, 36);
        write(out, 4, attrs);
        if (i >= 0) write(out + 32, 4, files[i].bytes.size());
        return call(3, 1);
    }
    if (fn == "CreateDirectory" || fn == "CreateDirectoryEx") {
        bool ext = fn == "CreateDirectoryEx";
        return call(ext ? 3 : 2, makeDirectory(key(ext)));
    }
    if (fn == "RemoveDirectory") return call(1, removeDirectory(key(0)));
    if (fn == "CopyFile" || fn == "MoveFile" || fn == "MoveFileEx") {
        bool move = fn != "CopyFile";
        unsigned n = fn == "MoveFile" ? 2 : 3;
        bool replace = fn == "MoveFileEx" ? (arg(2) & 1) : !move && !arg(2);
        string from = key(0), to = key(1);
        int src = findFile(from), dest = findFile(to);
        if (src < 0) return error(n, 2);
        if (to.empty() || isDirectory(to) || !isDirectory(fileParent(to))) return error(n, 3);
        if (src == dest || (dest >= 0 && !replace)) return error(n, 80);
        for (const auto& h : handles)
            if ((move && h.file == unsigned(src)) || h.file == unsigned(dest)) return error(n, 32);
        unsigned old = dest < 0 ? 0 : unsigned(files[dest].bytes.size());
        if (!move && files[src].bytes.size() > MaxStorage - stored + old) return error(n, 112);
        if (dest < 0) dest = newEntry(to);
        if (dest < 0) return call(n, 0);
        stored -= old;
        if (move) {
            files[dest].bytes = std::move(files[src].bytes);
            files[src].removed = true;
            files[src].asset = false;
        } else {
            files[dest].bytes = files[src].bytes;
            stored += unsigned(files[src].bytes.size());
        }
        work += files[dest].bytes.size() / 64;
        files[dest].asset = false;
        modified = true;
        return call(n, 1);
    }
    return false;
}

bool Process::shellCall(const string& name, Word& result, unsigned& count)
{
    bool wide = name.back() == 'W';
    if (name == "SHCreateDirectoryExW" || name == "SHCreateDirectoryExA") {
        count = 3;
        string key = fileKey(text(arg(1), wide, 513), currentDirectory);
        result = isDirectory(key) ? 183 : makeDirectory(key, true) ? 0 : lastError;
        return true;
    }
    bool special = name == "SHGetSpecialFolderPathW" || name == "SHGetSpecialFolderPathA";
    if (!special && name != "SHGetFolderPathW" && name != "SHGetFolderPathA") return false;
    count = special ? 4 : 5;
    auto id = unsigned(arg(special ? 2 : 1)) & 255;
    string path;
    switch (id) {
    case 0x26: case 0x2a: path = "."; break;
    case 0x1a: case 0x1c: path = "Users\\Player\\AppData"; break;
    case 0x28: path = "Users\\Player"; break;
    case 5: path = "Users\\Player\\Documents"; break;
    default: result = special ? 0 : 0x80070057; return true;
    }
    if (!makeDirectory(path, true)) { result = special ? 0 : 0x80070005; return true; }
    putText(arg(special ? 1 : 4), absolute(path), wide, 260);
    result = special ? 1 : 0;
    return true;
}
}
