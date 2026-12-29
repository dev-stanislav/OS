#include "engine.h"

namespace wincompat
{
// PE resource directories use offsets relative to their root. Only the
// final data entry has an RVA relative to the start of the virtual image.
Resource Process::resource(Word type, Word name, bool wide, unsigned language)
{
    if (!resourceRva || !resourceBytes) return {};
    const Word base = image.base + resourceRva;
    auto has = [&](Word at, Word n) { return at <= resourceBytes && n <= resourceBytes - at; };
    Word offset = 0;
    for (unsigned level = 0; level < 3; ++level) {
        if (!has(offset, 16)) return {};
        unsigned n = unsigned(read(base + offset + 12, 2) + read(base + offset + 14, 2));
        offset += 16;
        if (!n || n > 65536 || !has(offset, 8 * n)) return {};
        Word key = !level ? type : level == 1 ? name : language & 0xffff;
        string label;
        if (key > 65535) {
            label = lower(text(key, wide, 256));
            if (label.size() > 1 && label[0] == '#') {
                char* end = nullptr;
                long number = std::strtol(label.c_str() + 1, &end, 10);
                if (!*end && number >= 0 && number <= 65535) key = unsigned(number);
            }
        }
        Word found = 0;
        for (unsigned i = 0; i < n && state != State::Error; ++i) {
            Word entry = base + offset + i * 8;
            Word id = read(entry, 4);
            bool match = level == 2 && !language;
            if (id & 0x80000000u) {
                if (key <= 65535) continue;
                Word pos = id & 0x7fffffffu;
                if (!has(pos, 2)) return {};
                unsigned units = unsigned(read(base + pos, 2));
                if (units > 256 || !has(pos + 2, units * 2)) continue;
                match = lower(text(base + pos + 2, true, units, true)) == label;
            } else match = match || key == id;
            if (match) { found = read(entry + 4, 4); break; }
        }
        if (!found || bool(found & 0x80000000u) != (level < 2)) return {};
        offset = found & 0x7fffffffu;
    }
    if (!has(offset, 16)) return {};
    Word rva = read(base + offset, 4);
    unsigned bytes = unsigned(read(base + offset + 4, 4));
    if (rva >= image.size || bytes > image.size - rva) return {};
    return {base + offset, image.base + rva, bytes};
}

bool Process::resourceCall(const string& name, Word& result, unsigned& count)
{
    const bool wide = name.back() == 'W';
    const Word module = arg(0);
    auto errorCode = [&](unsigned code) {
        lastError = code;
        result = 0;
        return true;
    };
    if (name == "LoadStringW" || name == "LoadStringA") {
        count = 4;
        if (module && module != mainHandle) return errorCode(126);
        unsigned id = unsigned(arg(1)) & 65535;
        auto data = resource(6, (id >> 4) + 1, wide);
        unsigned offset = 0;
        for (unsigned i = 0; i <= (id & 15); ++i) {
            if (offset + 2 > data.bytes) return errorCode(1814);
            unsigned units = unsigned(read(data.address + offset, 2));
            offset += 2;
            if (units * 2 > data.bytes - offset) return errorCode(1812);
            if (i == (id & 15)) {
                Word dest = arg(2), source = data.address + offset;
                int capacity = signed32(arg(3));
                if (wide && !capacity && dest) {
                    setPointer(dest, source);
                    result = units;
                } else if (capacity > 0 && dest) {
                    result = putText(dest, text(source, true, units, true), wide, unsigned(capacity));
                } else return errorCode(87);
                return true;
            }
            offset += units * 2;
        }
        return errorCode(1814);
    }
    if (name == "FindResourceW" || name == "FindResourceA" || name == "FindResourceExW" || name == "FindResourceExA") {
        const bool extended = name.find("Ex") != string::npos;
        count = extended ? 4 : 3;
        if (module && module != mainHandle) return errorCode(126);
        auto data = resource(arg(extended ? 1 : 2), arg(extended ? 2 : 1), wide, extended ? unsigned(arg(3)) : 0);
        if (!data.handle) return errorCode(1814);
        result = data.handle;
        for (auto& entry : resources) if (entry.handle == result) return true;
        if (resources.size() >= 4096) return errorCode(8);
        resources.push_back(data);
        return true;
    }
    if (name == "FreeResource" || name == "LockResource") {
        count = 1;
        for (auto& data : resources) {
            if (data.address != module) continue;
            result = name == "LockResource" ? data.address : 0;
            return true;
        }
        return errorCode(6);
    }
    if (name != "LoadResource" && name != "SizeofResource") return false;
    count = 2;
    if (module && module != mainHandle) return errorCode(126);
    Word handle = arg(1);
    for (auto& data : resources) {
        if (data.handle != handle) continue;
        result = name == "LoadResource" ? data.address : data.bytes;
        return true;
    }
    return errorCode(1814);
}
}
