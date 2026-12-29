// PE32 and PE32+ application images, interpreted at their preferred virtual
// addresses. All offsets and permissions below refer to the emulated process.
#include "engine.h"

namespace wincompat
{
namespace
{
Word get(const void* source, size_t bytes)
{
    Word result = 0;
    memcpy(&result, source, bytes);
    return result;
}

string quote(const string& arg)
{
    if (!arg.empty() && arg.find_first_of(" \t\"") == string::npos) return arg;
    string result = "\"";
    unsigned slashes = 0;
    for (char c : arg) {
        if (c == '\\') ++slashes;
        else {
            result += string(c == '"' ? 2 * slashes + 1 : slashes, '\\');
            result += c;
            slashes = 0;
        }
    }
    return result + string(2 * slashes, '\\') + "\"";
}
}

bool Process::load(string_view file, const vector<string>& args)
{
    if (file.size() > MaxFile) return fail("EXE exceeds the 32 MiB file limit");
    const auto* raw = reinterpret_cast<const Byte*>(file.data());
    if (file.size() < 64 || get(raw, 2) != 0x5a4d) return fail("Not a Windows executable (MZ header missing)");
    uint32_t start = uint32_t(get(raw + 60, 4));
    if (start < 64 || start > file.size() - 24 || get(raw + start, 4) != 0x4550)
        return fail("Not a PE application. DOS and Windows 16-bit EXEs are unsupported");
    const Byte* coff = raw + start + 4;
    Word arch = get(coff, 2);
    if (arch != 0x14c && arch != 0x8664) return fail("Unsupported Windows CPU " + hex(arch) + ". Use x86 or x64");
    info.x64 = arch == 0x8664;
    unsigned flags = unsigned(get(coff + 18, 2));
    if (flags & 0x2000) return fail("This file is a DLL, not an EXE");
    if (!(flags & 2)) return fail("The PE file is not an application");
    unsigned sections = unsigned(get(coff + 2, 2));
    unsigned optSize = unsigned(get(coff + 16, 2));
    unsigned directory = info.x64 ? 112 : 96;
    if (!sections || sections > 96 || optSize < directory || start + 24 + optSize + sections * 40 > file.size())
        return fail("Truncated PE headers");
    const Byte* opt = coff + 20;
    if (get(opt, 2) != (info.x64 ? 0x20b : 0x10b)) return fail("Architecture and PE header disagree");
    unsigned subsystem = unsigned(get(opt + 68, 2));
    if (subsystem != 2 && subsystem != 3) return fail("Only Windows console and desktop applications are supported");
    info.graphical = subsystem == 2;
    info.entryRva = uint32_t(get(opt + 16, 4));
    info.imageBytes = uint32_t(get(opt + 56, 4));
    Word base = get(opt + (info.x64 ? 24 : 28), ptr());
    unsigned headers = unsigned(get(opt + 60, 4));
    if (!info.imageBytes || info.imageBytes > MaxImage || headers > file.size() || headers > info.imageBytes ||
        headers < start + 24 + optSize + sections * 40 || info.entryRva >= info.imageBytes ||
        base < 0x10000 || base > (info.x64 ? 0x7fff00000000ull : 0xff000000ull) - info.imageBytes)
        return fail("Invalid PE address range or image larger than 48 MiB");
    unsigned dirs = unsigned(get(opt + directory - 4, 4));
    if (dirs > (optSize - directory) / 8) return fail("Truncated PE directories");
    auto rva = [&](unsigned index) -> uint32_t {
        return index < dirs ? uint32_t(get(opt + directory + 8 * index, 4)) : 0;
    };
    if (rva(14)) return fail("Managed .NET programs need a CLR. Use a native x86 or x64 EXE");
    resourceRva = rva(2);
    if (resourceRva) {
        resourceBytes = unsigned(get(opt + directory + 20, 4));
        if (resourceRva >= info.imageBytes || resourceBytes > info.imageBytes - resourceRva)
            return fail("Invalid PE resource directory");
    }
    if (!image.create(base, info.imageBytes)) return fail("Not enough memory for this application");
    pages.resize((info.imageBytes + 4095) >> 12);
    memcpy(image.data, raw, headers);
    for (unsigned i = 0; i < (headers + 4095) / 4096; ++i) pages[i] = Read;
    struct Region { unsigned start, end; };
    vector<Region> regions;
    for (unsigned i = 0; i < sections; ++i) {
        const Byte* sec = opt + optSize + i * 40;
        unsigned memorySize = unsigned(get(sec + 8, 4)), address = unsigned(get(sec + 12, 4));
        unsigned diskSize = unsigned(get(sec + 16, 4)), position = unsigned(get(sec + 20, 4));
        unsigned protection = unsigned(get(sec + 36, 4));
        if (!memorySize) memorySize = diskSize;
        if (!memorySize) continue;
        if (address < headers || memorySize > image.size || address > image.size - memorySize ||
            (diskSize && (position > file.size() || diskSize > file.size() - position)))
            return fail("Section outside the file or virtual image");
        for (auto region : regions)
            if (address < region.end && address + memorySize > region.start) return fail("Overlapping PE sections");
        regions.push_back({address, address + memorySize});
        if (diskSize) memcpy(image.data + address, raw + position, std::min(memorySize, diskSize));
        unsigned rights = (protection & 0x40000000 ? Read : 0) | (protection & 0x80000000 ? Write : 0) |
                          (protection & 0x20000000 ? Execute : 0);
        for (unsigned j = address >> 12; j <= (address + memorySize - 1) >> 12; ++j) pages[j] |= rights;
    }
    if (!(pages[info.entryRva >> 12] & Execute)) return fail("No executable entry point");
    cpu.ip = image.base + info.entryRva;
    state = State::Running;
    if (!setup(args)) return false;
    if (rva(1) && !readImports(rva(1), unsigned(get(opt + directory + 12, 4)))) return false;
    info.imports = unsigned(imports.size());
    return state != State::Error;
}

bool Process::setup(const vector<string>& args)
{
    if (args.size() > 128) return fail("Too many arguments");
    info.name = args.empty() ? "Program.exe" : args.front();
    if (info.name.size() > 4096) return fail("Program name too long");
    // Addresses stay in the low 32 bits even in the 64-bit guest. Select
    // the arena without colliding with the image or changing its base.
    Word arena = image.base < 0x24000000 && image.base + image.size > 0x20000000 ? 0x50000000 : 0x20000000;
    if (!heap.create(arena, HeapBytes) || !stack.create(arena + 16 * MiB, StackBytes) ||
        !environment.create(arena + 24 * MiB, 65536))
        return fail("Not enough memory to start the application");
    gate = arena + 32 * MiB;
    returned = gate + 16 * (MaxImports + DisplayMethods);
    cpu.r[SP] = stack.base + stack.size - 256;
    push(returned);
    mainHandle = image.base;

    // The compatibility process has its own empty environment, command
    // line and TLS slots. Never expose the system shell environment.
    unsigned n = unsigned(args.empty() ? 1 : args.size());
    argsA = reserve((n + 1) * ptr());
    argsW = reserve((n + 1) * ptr());
    argc = n;
    string cmd;
    unsigned tail = 0;
    for (unsigned i = 0; i < n; ++i) {
        string s = i ? args[i] : "C:\\Programs\\" + info.name;
        if (s.size() > 8192 || cmd.size() + s.size() > MaxString / 2) return fail("Command line too long");
        if (i) cmd += ' ';
        cmd += quote(s);
        if (!i) tail = unsigned(cmd.size()) + (n > 1);
        setPointer(argsA + i * ptr(), allocateText(s, false));
        setPointer(argsW + i * ptr(), allocateText(s, true));
    }
    commandA = allocateText(cmd, false);
    commandW = allocateText(cmd, true);
    tailA = commandA + tail;
    tailW = commandW + encodeWide(cmd.substr(0, tail)).size();
    envA = reserve(16);
    envW = reserve(16);
    Word teb = environment.base, peb = teb + 4096;
    setPointer(teb, trim(~Word(0)));
    setPointer(teb + ptr(), stack.base + stack.size);
    setPointer(teb + 2 * ptr(), stack.base);
    setPointer(teb + 6 * ptr(), teb);
    setPointer(teb + 12 * ptr(), peb);
    setPointer(peb + 2 * ptr(), image.base);
    setPointer(peb + 3 * ptr(), peb + 512);
    setPointer(peb + 4 * ptr(), peb + 1024);
    setPointer(peb + 6 * ptr(), heap.base);
    setPointer(teb + 8192, argc);
    setPointer(teb + 8208, argsA);
    setPointer(teb + 8224, argsW);
    setPointer(teb + 8240, envA);
    setPointer(teb + 8256, envW);
    setPointer(teb + 8272, commandA);
    setPointer(teb + 8288, commandW);
    write(teb + 8312, 4, 0x4000); // _O_TEXT
    return state != State::Error;
}

bool Process::readImports(uint32_t table, uint32_t length)
{
    if (length < 20 || table > image.size || length > image.size - table)
        return fail("Invalid import directory");
    auto label = [&](Word offset, string& out) {
        if (offset >= image.size) return false;
        const Byte* s = image.data + offset;
        for (unsigned i = 0; i < 512 && offset + i < image.size; ++i) {
            if (s[i] == 0) return !out.empty();
            if (s[i] < 32 || s[i] >= 127) return false;
            out += char(s[i]);
        }
        return false;
    };
    for (unsigned i = 0; i < 256 && i * 20 + 20 <= length; ++i) {
        const Byte* entry = image.data + table + i * 20;
        Word lookup = get(entry, 4), name = get(entry + 12, 4), slots = get(entry + 16, 4);
        if (!lookup && !name && !slots) return true;
        if (!lookup) lookup = slots;
        string lib;
        if (!lookup || !slots || !label(name, lib)) return fail("Invalid DLL name or import table");
        lib = lower(lib);
        info.libraries.push_back(lib);
        bool crt = lib == "msvcrt.dll" || lib == "ucrtbase.dll" || lib == "msvcr100.dll" ||
                   lib == "msvcr110.dll" || lib == "msvcr120.dll" || lib == "vcruntime140.dll" ||
                   lib.find("api-ms-win-crt-") == 0;
        for (;; lookup += ptr(), slots += ptr()) {
            if (lookup + ptr() > image.size || slots + ptr() > image.size)
                return fail("Import entry outside the virtual image");
            Word symbol = get(image.data + lookup, ptr());
            if (!symbol) break;
            if (imports.size() >= MaxImports) return fail("Too many imported functions");
            Import fn{lib, string(), crt};
            if (symbol & sign(ptr() * 8)) fn.name = "#" + std::to_string(unsigned(symbol & 65535));
            else if (!label(symbol + 2, fn.name)) return fail("Invalid import name");
            // An import slot holds a virtual token only. Resolution is by
            // name in the interpreter, never through a native DLL loader.
            Word token = gate + 16 * imports.size();
            if (crt) {
                if (fn.name == "__argc") token = environment.base + 8192;
                if (fn.name == "__argv") token = environment.base + 8208;
                if (fn.name == "__wargv") token = environment.base + 8224;
                if (fn.name == "_environ") token = environment.base + 8240;
                if (fn.name == "_wenviron") token = environment.base + 8256;
                if (fn.name == "_acmdln") token = environment.base + 8272;
                if (fn.name == "_wcmdln") token = environment.base + 8288;
                if (fn.name == "_fmode") token = environment.base + 8312;
                if (fn.name == "_commode") token = environment.base + 8328;
                if (fn.name == "_iob") token = environment.base + 8448;
            }
            imports.push_back(std::move(fn));
            memcpy(image.data + slots, &token, ptr());
        }
    }
    return fail("Unterminated import directory");
}
}
