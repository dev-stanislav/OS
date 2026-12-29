#include "engine.h"

namespace wincompat
{
namespace
{
constexpr string_view oldSignature = "MWFS1\r\n";
constexpr string_view signature = "MWFS2\r\n";
}

bool Runtime::restore(string_view data)
{
    if (p->state != State::Running || p->started || !p->files.empty()) return false;
    if (data.empty()) return true;
    bool legacy = data.substr(0, signature.size()) == oldSignature;
    if (data.size() > MaxStorage + 131072 || (!legacy && data.substr(0, signature.size()) != signature))
        return p->fail("Invalid application storage header");
    data.remove_prefix(signature.size());
    while (!data.empty()) {
        if (data.size() < 8 || p->files.size() >= MaxFiles) return p->fail("Invalid file table");
        uint32_t nameSize = 0, size = 0;
        memcpy(&nameSize, data.data(), 4);
        memcpy(&size, data.data() + 4, 4);
        data.remove_prefix(8);
        bool directory = !legacy && (nameSize & 0x80000000u);
        bool removed = !legacy && (nameSize & 0x40000000u);
        if (!legacy) nameSize &= 0x3fffffff;
        if (((directory || removed) && size) || !nameSize || nameSize > 240 || nameSize > data.size() ||
            size > MaxStorage - p->stored || size > data.size() - nameSize) return p->fail("Truncated application storage");
        string key(data.substr(0, nameSize));
        if (key == "." || fileKey(key) != key || p->entry(key) >= 0) return p->fail("Invalid application file name");
        data.remove_prefix(nameSize);
        p->files.push_back({std::move(key), string(data.substr(0, size)), directory, removed});
        p->stored += size;
        data.remove_prefix(size);
    }
    return true;
}

bool Runtime::mount(const string& name, string bytes, bool directory)
{
    if (p->state != State::Running || p->started || (directory && !bytes.empty())) return false;
    string key = fileKey(name);
    if (key.empty() || key == ".") return p->fail("Invalid game asset name");
    if (p->entry(key) >= 0) return true; // A saved modification or deletion takes priority.
    if (bytes.size() > MaxStorage - p->stored || p->files.size() >= MaxFiles)
        return p->fail("Too many game files or more than 32 MiB of data");
    p->stored += unsigned(bytes.size());
    p->files.push_back({std::move(key), std::move(bytes), directory, false, true});
    return true;
}

const vector<File>& Runtime::files() const { return p->files; }

bool Runtime::hasPrograms() const
{
    for (const auto& f : p->files)
        if (!f.removed && !f.asset && !f.directory && f.name.size() > 4 &&
            fileEqual(string_view(f.name).substr(f.name.size() - 4), ".exe")) return true;
    return false;
}

bool Runtime::modified() const { return p->modified; }
void Runtime::saved() { p->modified = false; }

string Runtime::snapshot() const
{
    string result(signature);
    for (const auto& f : p->files) {
        if (f.name.empty() || f.asset) continue;
        uint32_t flags = (uint32_t(f.directory) << 31) | (uint32_t(f.removed) << 30);
        uint32_t header[] = {flags | uint32_t(f.name.size()), uint32_t(f.bytes.size())};
        result.append(reinterpret_cast<const char*>(header), sizeof(header));
        result += f.name;
        result += f.bytes;
    }
    return result;
}

OpenFile* Process::handle(Word id)
{
    if (id < Handle || id >= Handle + MaxHandles) return nullptr;
    auto& h = handles[id - Handle];
    return h.file < files.size() ? &h : nullptr;
}

bool Process::truncateFile(unsigned file, Word length)
{
    auto& data = files[file].bytes;
    if (length > MaxStorage - stored + data.size()) { lastError = 112; return false; }
    if (length == data.size()) return true;
    stored = unsigned(stored - data.size() + length);
    data.resize(size_t(length));
    files[file].asset = false;
    modified = true;
    return true;
}

Word Process::openFile(const string& name, unsigned access, unsigned disposition)
{
    string key = fileKey(name, currentDirectory);
    if (key.empty()) { lastError = 123; return 0; }
    if (isDirectory(key)) { lastError = 5; return 0; }
    if (!isDirectory(fileParent(key))) { lastError = 3; return 0; }
    unsigned next = 0;
    while (next < MaxHandles && handle(Handle + next)) ++next;
    if (next == MaxHandles) { lastError = 4; return 0; }
    bool readable = access & (0x80000000u | 0x10000000u | 1);
    bool writable = access & (0x40000000u | 0x10000000u | 2 | 4);
    if (disposition < 1 || disposition > 5) { lastError = 87; return 0; }
    int id = findFile(key);
    bool exists = id >= 0;
    if (!exists) {
        if (disposition == 3 || disposition == 5) { lastError = 2; return 0; }
        if (!writable) { lastError = 5; return 0; }
        id = newEntry(key);
        if (id < 0) return 0;
        modified = true;
    } else if (disposition == 1) {
        lastError = 80;
        return 0;
    } else if (disposition == 2 || disposition == 5) {
        if (!writable) { lastError = 5; return 0; }
        truncateFile(unsigned(id), 0);
    }
    handles[next] = {unsigned(id), 0, readable, writable, bool((access & 4) && !(access & 2))};
    lastError = exists && (disposition == 2 || disposition == 4) ? 183 : 0;
    return Handle + next;
}

bool Process::removeFile(const string& path)
{
    int id = findFile(fileKey(path, currentDirectory));
    if (id < 0) { lastError = 2; return false; }
    for (auto& h : handles)
        if (h.file == unsigned(id)) { lastError = 32; return false; }
    auto& file = files[size_t(id)];
    stored -= unsigned(file.bytes.size());
    file.bytes.clear();
    file.removed = true;
    file.asset = false;
    modified = true;
    return true;
}

unsigned Process::readFile(OpenFile& h, Word dest, Word size)
{
    if (!h.read) { lastError = 5; return 0; }
    auto& bytes = files[h.file].bytes;
    unsigned n = h.offset >= bytes.size() ? 0 : unsigned(std::min(size, Word(bytes.size() - h.offset)));
    if (n) {
        Byte* target = span(dest, n, Write);
        if (!target) return 0;
        memcpy(target, bytes.data() + h.offset, n);
        h.offset += n;
        work += n;
    }
    if (n < size) h.end = true;
    return n;
}

bool Process::writeFile(OpenFile& h, string_view data)
{
    if (!h.write) { lastError = 5; return false; }
    if (data.empty()) return true;
    auto& bytes = files[h.file].bytes;
    if (h.append) h.offset = unsigned(bytes.size());
    Word end = h.offset + Word(data.size());
    if (end > bytes.size() && !truncateFile(h.file, end)) return false;
    memcpy(bytes.data() + h.offset, data.data(), data.size());
    h.offset = unsigned(end);
    files[h.file].asset = false;
    modified = true;
    work += data.size();
    return true;
}

bool Process::fileCall(const string& name, Word& result, unsigned& count)
{
    const bool wide = name.back() == 'W';
    auto call = [&](unsigned n, Word value) { count = n; result = value; return true; };
    auto error = [&](unsigned n, unsigned code, Word ret = 0) { lastError = code; return call(n, ret); };
    Word a = arg(0);
    if (name == "CreateFileA" || name == "CreateFileW") {
        Word id = openFile(text(a, wide, 512), unsigned(arg(1)), unsigned(arg(4)));
        return call(7, id ? id : trim(~Word(0)));
    }
    if (name == "DeleteFileA" || name == "DeleteFileW") return call(1, removeFile(text(a, wide, 512)));
    OpenFile* h = handle(a);
    if (name == "CloseHandle") {
        if (!h) return error(1, 6);
        *h = {};
        return call(1, 1);
    }
    if (name == "FlushFileBuffers") return h ? call(1, 1) : error(1, 6);
    if (name == "GetFileType") return h ? call(1, 1) : error(1, 6);
    if (name == "WriteFile" || name == "ReadFile") {
        Word length = uint32_t(arg(2)), transferred = arg(3);
        if (transferred) write(transferred, 4, 0);
        if (!h) return error(5, 6);
        if (arg(4)) return error(5, 87);
        if (name == "ReadFile") {
            if (!h->read) return error(5, 5);
            length = readFile(*h, arg(1), length);
        } else if (length) {
            if (length > MaxStorage) return error(5, 112);
            const Byte* data = span(arg(1), length);
            if (!data || !writeFile(*h, string_view(reinterpret_cast<const char*>(data), size_t(length)))) return call(5, 0);
        }
        if (transferred) write(transferred, 4, length);
        return call(5, 1);
    }
    if (name == "GetFileSize" || name == "GetFileSizeEx") {
        bool large = name == "GetFileSizeEx";
        if (!h) return error(2, 6, large ? 0 : 0xffffffff);
        Word size = files[h->file].bytes.size();
        if (large) write(arg(1), 8, size);
        else if (arg(1)) write(arg(1), 4, 0);
        return call(2, large ? 1 : size);
    }
    if (name == "SetEndOfFile") {
        if (!h || !h->write) return error(1, h ? 5 : 6);
        return call(1, truncateFile(h->file, h->offset));
    }
    if (name == "SetFilePointer" || name == "SetFilePointerEx") {
        bool large = name == "SetFilePointerEx";
        unsigned dest = large && !info.x64 ? 3 : 2;
        unsigned n = dest + 2, invalid = large ? 0 : 0xffffffff;
        if (!h) return error(n, 6, invalid);
        Word offset = extend(arg(1), 32);
        if (large) offset = info.x64 ? arg(1) : uint32_t(arg(1)) | (arg(2) << 32);
        else if (arg(2)) offset = uint32_t(offset) | (read(arg(2), 4) << 32);
        unsigned method = uint32_t(arg(dest + 1));
        if (method > 2) return error(n, 87, invalid);
        if (method == 1) offset += h->offset;
        if (method == 2) offset += files[h->file].bytes.size();
        if (offset > MaxStorage) return error(n, 131, invalid);
        h->offset = unsigned(offset);
        h->end = false;
        if (arg(dest)) write(arg(dest), large ? 8 : 4, large ? offset : 0);
        lastError = 0;
        return call(n, large ? 1 : offset);
    }
    return pathCall(name, result, count);
}
}
