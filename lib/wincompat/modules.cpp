#include "engine.h"

namespace wincompat
{
// Only built-in compatibility modules can be found. A reference is a virtual
// handle, and a resolved address is a call token of this interpreter.
namespace
{
constexpr Word first = 0x800;
constexpr const char* names[] = {
    "kernel32.dll", "user32.dll", "gdi32.dll", "comctl32.dll", "shell32.dll",
    "shfolder.dll", "ddraw.dll", "msimg32.dll", "winmm.dll", "msvcrt.dll"
};
constexpr unsigned totalModules = sizeof(names) / sizeof(*names);
constexpr const char* optional[][9] = {
    {"GetTickCount", "GetTickCount64", "Sleep", "QueryPerformanceCounter", "QueryPerformanceFrequency", "GetModuleHandleW"},
    {"GetDpiForWindow", "SetProcessDPIAware", "GetSystemMetrics", "MessageBoxA", "MessageBoxW"},
    {"BitBlt", "StretchBlt", "CreateCompatibleDC", "DeleteDC"},
    {"InitCommonControls", "InitCommonControlsEx"},
    {"SHGetFolderPathA", "SHGetFolderPathW"},
    {"SHGetFolderPathA", "SHGetFolderPathW"},
    {"DirectDrawCreate", "DirectDrawCreateEx", "DirectDrawCreateClipper"},
    {"TransparentBlt"},
    {"timeGetTime", "timeBeginPeriod", "timeEndPeriod", "PlaySoundA", "PlaySoundW"},
    {"malloc", "realloc", "calloc", "free", "memcpy", "memset"}
};
static_assert(totalModules == sizeof(optional) / sizeof(*optional));
}

bool Process::moduleCall(const string& name, Word& result, unsigned& count)
{
    if (name != "LoadLibraryA" && name != "LoadLibraryW" && name != "LoadLibraryExA" && name != "LoadLibraryExW" &&
        name != "GetModuleHandleA" && name != "GetModuleHandleW" && name != "FreeLibrary" && name != "GetProcAddress")
        return false;
    auto error = [&](unsigned code) {
        lastError = code;
        result = 0;
        return true;
    };
    Word a = arg(0);
    count = 1;
    if (name == "FreeLibrary" || name == "GetProcAddress") {
        bool lookup = name == "GetProcAddress";
        if (lookup) count = 2;
        if (a < first || a >= first + totalModules) return error(6);
        unsigned index = unsigned(a - first);
        if (!lookup) {
            if (!moduleRefs[index]) return error(6);
            --moduleRefs[index];
            result = 1;
            return true;
        }
        if (arg(1) <= 65535) return error(127);
        string symbol = text(arg(1), false, 256);
        bool exported = false;
        for (auto entry : optional[index]) if (entry && symbol == entry) exported = true;
        if (!exported) return error(127);
        for (size_t i = 0; i < imports.size(); ++i) {
            if (imports[i].library != names[index] || imports[i].name != symbol) continue;
            result = gate + i * 16;
            return true;
        }
        if (imports.size() >= MaxImports) return error(8);
        result = gate + imports.size() * 16;
        imports.push_back({names[index], std::move(symbol), index == 9});
        return true;
    }
    bool open = name.front() == 'L';
    if (name == "LoadLibraryExA" || name == "LoadLibraryExW") count = 3;
    if (!a) {
        if (open) return error(87);
        result = mainHandle;
        return true;
    }
    string dll = lower(text(a, name.back() == 'W', 513));
    if (!open && dll == lower(info.name)) { result = mainHandle; return true; }
    if (dll.find('.') == string::npos) dll += ".dll";
    for (unsigned i = 0; i < totalModules; ++i) {
        if (dll != names[i]) continue;
        if (open) ++moduleRefs[i];
        else if (!moduleRefs[i] && i != 0 && std::find(info.libraries.begin(), info.libraries.end(), dll) == info.libraries.end())
            return error(126);
        result = first + i;
        return true;
    }
    return error(126);
}
}
