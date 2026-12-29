#include "engine.h"
#include <ctime>

namespace wincompat
{
namespace
{
constexpr Word StdIn = 0x20, StdOut = 0x24, StdErr = 0x28;
bool console(Word handle) { return handle == StdIn || handle == StdOut || handle == StdErr; }
}

bool Process::systemCall(const string& name, Word& result, unsigned& count)
{
    const bool wide = name.back() == 'W';
    const auto call = [&](unsigned n, Word value) {
        count = n;
        result = value;
        return true;
    };
    const auto errorCode = [&](unsigned n, uint32_t code) {
        lastError = code;
        return call(n, 0);
    };
    auto a = arg(0);
    if (name.find("FindResource") == 0 || name == "SizeofResource" || name == "LoadResource" ||
        name == "LockResource" || name == "FreeResource")
        return resourceCall(name, result, count);
    if (name == "ExitProcess" || name == "ExitThread") { quit(uint32_t(a)); return true; }
    if (name == "SetUnhandledExceptionFilter") {
        Word old = exceptionFilter;
        exceptionFilter = a;
        return call(1, old);
    }
    if (name == "GetLastError") return call(0, lastError);
    if (name == "IsProcessorFeaturePresent") {
        // SSE, SSE2, RDTSC and distinct executable/data pages on the virtual CPU.
        unsigned feature = uint32_t(a);
        return call(1, feature == 6 || feature == 10 || feature == 8 || feature == 12);
    }
    if (name == "InitializeSListHead") {
        if (auto* dest = span(a, 2 * ptr(), Write)) memset(dest, 0, 2 * ptr());
        return call(1, 0);
    }
    if (name == "SetLastError") { lastError = uint32_t(a); return call(1, 0); }
    if (name == "GetCurrentProcessId" || name == "GetCurrentThreadId") return call(0, 1);
    if (name == "GetCurrentProcess") return call(0, trim(-Word(1)));
    if (name == "GetCurrentThread") return call(0, trim(-Word(2)));
    if (name == "GetTickCount" || name == "GetTickCount64")
        return call(0, name == "GetTickCount" ? uint32_t(ticks) : ticks);
    if (name == "QueryPerformanceFrequency" || name == "QueryPerformanceCounter") {
        write(a, 8, name == "QueryPerformanceFrequency" ? 1000 : ticks);
        return call(1, 1);
    }
    if (name == "Sleep" || name == "SleepEx") {
        wake = ticks + uint32_t(a);
        if (state == State::Running) state = State::Sleeping;
        return call(name == "Sleep" ? 1 : 2, 0);
    }
    if (name == "GetSystemTimeAsFileTime" || name == "GetSystemTimePreciseAsFileTime") {
        write(a, 8, (Word(std::time(nullptr)) + 11644473600ull) * 10000000);
        return call(1, 0);
    }
    if (name == "GetLocalTime" || name == "GetSystemTime") {
        auto now = std::time(nullptr);
        auto* t = name == "GetLocalTime" ? std::localtime(&now) : std::gmtime(&now);
        if (!t) return fail("System clock unavailable");
        int fields[] = {t->tm_year + 1900, t->tm_mon + 1, t->tm_wday, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec, 0};
        for (unsigned i = 0; i < 8; ++i) write(a + i * 2, 2, fields[i]);
        return call(1, 0);
    }
    if (name == "GetStdHandle") {
        int id = signed32(a);
        if (id != -10 && id != -11 && id != -12) return errorCode(1, 6);
        return call(1, id == -10 ? StdIn : id == -11 ? StdOut : StdErr);
    }
    if ((name == "ReadFile" || name == "WriteFile" || name == "GetFileType") && !console(a))
        return fileCall(name, result, count);
    if (name == "GetFileType") return call(1, 2);
    if (name == "GetConsoleMode" || name == "SetConsoleMode") {
        if (!console(a)) return errorCode(2, 6);
        auto& mode = a == StdIn ? consoleInputMode : consoleOutputMode;
        if (name == "GetConsoleMode") write(arg(1), 4, mode);
        else mode = uint32_t(arg(1));
        return call(2, 1);
    }
    if (name == "GetConsoleCP" || name == "GetConsoleOutputCP" || name == "GetACP" || name == "GetOEMCP")
        return call(0, codePage);
    // UTF-8 is not a double-byte code page.
    if (name == "IsDBCSLeadByte" && codePage == 65001) return call(1, 0);
    if (name == "IsDBCSLeadByteEx" && (a == 65001 || !a)) return call(2, 0);
    if (name == "SetConsoleCP" || name == "SetConsoleOutputCP") return a == codePage ? call(1, 1) : errorCode(1, 87);
    if (name == "SetConsoleTitleA" || name == "SetConsoleTitleW") {
        consoleTitle = text(a, wide, 512);
        return call(1, 1);
    }
    if (name == "GetConsoleTitleA" || name == "GetConsoleTitleW")
        return call(2, putText(a, consoleTitle, wide, unsigned(arg(1))));
    if (name == "WriteFile" || name == "WriteConsoleA" || name == "WriteConsoleW") {
        if (a != StdOut && a != StdErr) return errorCode(5, 6);
        unsigned n = unsigned(arg(2));
        if (n > MaxOutput || (!arg(1) && n) || arg(4)) return errorCode(5, 87);
        print(text(arg(1), wide, n, true));
        if (Word written = arg(3)) write(written, 4, n);
        return call(5, 1);
    }
    if (name == "ReadFile" || name == "ReadConsoleA" || name == "ReadConsoleW") {
        if (a != StdIn) return errorCode(5, 6);
        unsigned n = unsigned(arg(2));
        if (!arg(1) || arg(4)) return errorCode(5, 87);
        if (n && input.empty() && !eof && state == State::Running) { state = State::Input; return true; }
        unsigned got = putText(arg(1), input, wide, n, false);
        if (wide) {
            string bytes = encodeWide(input);
            input = decodeWide(string_view(bytes).substr(got * 2));
        } else input.erase(0, got);
        if (arg(3)) write(arg(3), 4, got);
        return call(5, 1);
    }
    if (name == "GetCommandLineA" || name == "GetCommandLineW") return call(0, wide ? commandW : commandA);
    if (name == "MulDiv") {
        int64_t product = int64_t(signed32(a)) * signed32(arg(1)), divisor = signed32(arg(2));
        if (!divisor) return call(3, 0xffffffffu);
        if (divisor < 0) { product = -product; divisor = -divisor; }
        int64_t answer = (product + (product < 0 ? -divisor / 2 : divisor / 2)) / divisor;
        return call(3, answer < -2147483647 || answer > 2147483647 ? 0xffffffffu : uint32_t(answer));
    }
    if (moduleCall(name, result, count)) return true;
    if (name == "GetModuleFileNameA" || name == "GetModuleFileNameW") {
        if (a && a != mainHandle) return errorCode(3, 6);
        return call(3, putText(arg(1), text(pointer(wide ? argsW : argsA), wide), wide, unsigned(arg(2))));
    }
    if (name == "GetEnvironmentStringsW" || name == "GetEnvironmentStrings" || name == "GetEnvironmentStringsA")
        return call(0, wide ? envW : envA);
    if (name == "FreeEnvironmentStringsA" || name == "FreeEnvironmentStringsW") return call(1, a == (wide ? envW : envA));
    if (name == "GetEnvironmentVariableA" || name == "GetEnvironmentVariableW") return errorCode(3, 203);
    if (name == "GetStartupInfoA" || name == "GetStartupInfoW") {
        unsigned bytes = info.x64 ? 104 : 68;
        if (auto* data = span(a, bytes, Write)) memset(data, 0, bytes);
        write(a, 4, bytes);
        setPointer(a + bytes - ptr() * 3, StdIn);
        setPointer(a + bytes - ptr() * 2, StdOut);
        setPointer(a + bytes - ptr(), StdErr);
        return call(1, 0);
    }
    if (name == "GetProcessHeap") return call(0, heap.base);
    if (name == "HeapAlloc" || name == "HeapFree" || name == "HeapReAlloc" || name == "HeapSize") {
        if (a != heap.base) return errorCode(name == "HeapReAlloc" ? 4 : 3, 6);
        if (name == "HeapAlloc") return call(3, reserve(arg(2)));
        if (name == "HeapFree") return call(3, release(arg(2)));
        if (name == "HeapReAlloc") return call(4, resizeBlock(arg(2), arg(3)));
        Word size = lengthOf(arg(2));
        return call(3, size ? size : trim(~Word(0)));
    }
    if (name == "LocalAlloc" || name == "GlobalAlloc") return call(2, reserve(arg(1)));
    if (name == "LocalFree" || name == "GlobalFree") return call(1, release(a) ? 0 : a);
    if (name == "LocalLock" || name == "GlobalLock") return call(1, lengthOf(a) ? a : 0);
    if (name == "LocalSize" || name == "GlobalSize") return call(1, lengthOf(a));
    if (name == "LocalUnlock" || name == "GlobalUnlock") { lastError = lengthOf(a) ? 0 : 6; return call(1, 0); }
    if (name == "TlsAlloc") {
        for (unsigned i = 1; i < 128; ++i) {
            if (occupied[i]) continue;
            occupied[i] = true;
            tls[i] = 0;
            return call(0, i);
        }
        return call(0, 0xffffffff);
    }
    if (name == "TlsGetValue" || name == "TlsSetValue" || name == "TlsFree") {
        unsigned n = name == "TlsSetValue" ? 2 : 1;
        if (a >= 128 || !occupied[a]) return errorCode(n, 87);
        lastError = 0;
        if (name == "TlsGetValue") return call(1, tls[a]);
        if (name == "TlsSetValue") tls[a] = arg(1);
        else occupied[a] = false;
        return call(n, 1);
    }
    if (name == "lstrlenA" || name == "lstrlenW") {
        string s = text(a, wide);
        return call(1, wide ? encodeWide(s).size() / 2 : s.size());
    }
    if (name == "lstrcpyA" || name == "lstrcpyW" || name == "lstrcatA" || name == "lstrcatW" ||
        name == "lstrcpynA" || name == "lstrcpynW") {
        bool sized = name[7] == 'n';
        string s = name[5] == 'a' ? text(a, wide) : string();
        s += text(arg(1), wide);
        putText(a, s, wide, sized ? unsigned(arg(2)) : MaxOutput);
        return call(sized ? 3 : 2, a);
    }
    if (name == "MultiByteToWideChar" || name == "WideCharToMultiByte") {
        bool targetWide = name == "MultiByteToWideChar";
        unsigned params = targetWide ? 6 : 8;
        int n = signed32(arg(3)), cap = signed32(arg(5));
        if ((a && a != 65001) || n == 0 || n < -1 || cap < 0) return errorCode(params, 87);
        string s = text(arg(2), !targetWide, n == -1 ? MaxString : unsigned(n), n != -1);
        unsigned need = unsigned(targetWide ? encodeWide(s).size() / 2 : s.size()) + unsigned(n == -1);
        if (cap) {
            if (unsigned(cap) < need) return errorCode(params, 122);
            putText(arg(4), s, targetWide, unsigned(cap), n == -1);
        }
        return call(params, need);
    }
    return fileCall(name, result, count);
}
}
