#include "engine.h"
#include <cmath>
#include <ctime>

namespace wincompat
{
bool Process::crtCall(const string& name, Word& result)
{
    auto value = [&](Word v) { result = v; return true; };
    if (name == "qsort") return sortCall();
    if (name[0] == 'f' || name == "remove" || name == "rewind" || name == "putc" || name == "getc" ||
        name == "clearerr" || name == "vfprintf" || name.find("_w") == 0 || name == "_unlink" ||
        name == "_fseeki64" || name == "_ftelli64" || name.find("__stdio_common_vf") == 0) {
        if (streamCall(name, result)) return true;
    }
    Word a = arg(0);
    Word data = environment.base;
    if (name == "_exit" || name == "quick_exit") { quit(uint32_t(a)); return true; }
    if (name == "exit" || name == "_cexit") {
        pending.entries = std::move(atExit);
        pending.finish = name == "exit";
        pending.exitStatus = uint32_t(a);
        nextInChain();
        return value(0);
    }
    if (name == "_crt_atexit" || name == "atexit") {
        if (!a || atExit.size() >= 512) return value(1);
        atExit.push_back(a);
        return value(0);
    }
    if (name == "_initterm" || name == "_initterm_e") {
        Word end = arg(1);
        if (end < a || end - a > 4096 * ptr() || (end - a) % ptr()) return fail("Invalid initializer list");
        pending.stopOnError = name == "_initterm_e";
        for (Word current = end; current > a; current -= ptr()) {
            Word proc = pointer(current - ptr());
            if (proc) pending.entries.push_back(proc);
        }
        nextInChain();
        return value(0);
    }
    if (name == "_set_app_type") { appType = unsigned(a); return value(0); }
    if (name == "_query_app_type") return value(appType);
    if (name == "_set_fmode") {
        if (uint32_t(a) != 0x4000 && uint32_t(a) != 0x8000) return value(22);
        write(data + 8312, 4, a);
        return value(0);
    }
    if (name == "_get_fmode") {
        if (!a) return value(22);
        write(a, 4, read(data + 8312, 4));
        return value(0);
    }
    if (name == "_get_narrow_winmain_command_line") return value(tailA);
    if (name == "_get_wide_winmain_command_line") return value(tailW);
    if (name == "_set_new_mode") {
        unsigned old = newMode;
        if (a > 1) return value(-1);
        newMode = unsigned(a);
        return value(old);
    }
    if (name == "_query_new_mode") return value(newMode);
    if (name == "_set_invalid_parameter_handler" || name == "__setusermatherr") {
        Word& slot = name == "__setusermatherr" ? mathHandler : invalidHandler;
        Word previous = slot;
        slot = a;
        return value(previous);
    }
    if (name == "_fpreset") {
        cpu.fpControl = 0x37f;
        cpu.fpTop = cpu.fpFlags = 0;
        return value(0);
    }
    if (name == "_controlfp_s" || name == "_controlfp") {
        // UCRT's abstract FP flags are not the x87 control word bit pattern.
        bool secure = name == "_controlfp_s";
        unsigned flags = unsigned(arg(secure)), mask = unsigned(arg(secure + 1));
        if (mask & ~(info.x64 ? 0x31fu : 0x7031fu)) return value(22);
        constexpr unsigned exceptions[] = {0x10, 0x80000, 8, 4, 2, 1};
        auto& control = cpu.fpControl;
        if (mask & 0x30000) {
            unsigned code = (flags >> 16) & 3;
            if (code == 3) return value(22);
            control = (control & ~0x300u) | (code == 0 ? 0x300 : code == 1 ? 0x200 : 0);
        }
        if (mask & 0x300) control = (control & ~0xc00u) | ((flags & 0x300) << 2);
        if (mask & 0x40000) control = (control & ~0x1000u) | ((flags & 0x40000) >> 6);
        unsigned current = ((control & 0xc00) >> 2) | ((control & 0x1000) << 6);
        if (!info.x64) current |= (control & 0x300) == 0 ? 0x20000 : (control & 0x300) == 0x200 ? 0x10000 : 0;
        for (unsigned i = 0; i < 6; ++i) {
            if (mask & exceptions[i]) control = (control & ~(1u << i)) | (unsigned(bool(flags & exceptions[i])) << i);
            if (control & (1u << i)) current |= exceptions[i];
        }
        if (secure && a) write(a, 4, current);
        return value(secure ? 0 : current);
    }
    if (name == "_configthreadlocale") {
        unsigned previous = localeMode;
        if (a > 2) return value(-1);
        if (a) localeMode = unsigned(a);
        return value(previous);
    }
    if (name == "_configure_narrow_argv" || name == "_configure_wide_argv")
        return value(a <= 1 ? 0 : 22); // argv is prepared without wildcard expansion.
    if (name == "_initialize_narrow_environment" || name == "_initialize_wide_environment")
        return value((name == "_initialize_narrow_environment" ? envA : envW) ? 0 : 12);
    if (name == "_get_initial_narrow_environment") return value(envA);
    if (name == "_get_initial_wide_environment") return value(envW);
    if (name == "setvbuf") {
        // Standard streams are unbuffered. No output is deferred in MiniOS.
        return value(a >= data + 8448 && a <= data + 8448 + 128 && arg(2) == 4 ? 0 : -1);
    }
    if (name == "abort") return fail("Application called abort()");
    if (name == "__getmainargs" || name == "__wgetmainargs") {
        bool wide = name == "__wgetmainargs";
        write(a, 4, argc);
        setPointer(arg(1), wide ? argsW : argsA);
        setPointer(arg(2), wide ? envW : envA);
        return value(0);
    }
    if (name == "__p___argc") return value(data + 8192);
    if (name == "__p___argv") return value(data + 8208);
    if (name == "__p___wargv") return value(data + 8224);
    if (name == "__p__environ") return value(data + 8240);
    if (name == "__p__wenviron") return value(data + 8256);
    if (name == "__p__acmdln") return value(data + 8272);
    if (name == "__p__wcmdln") return value(data + 8288);
    if (name == "__p__fmode") return value(data + 8312);
    if (name == "__p__commode") return value(data + 8328);
    if (name == "_errno") return value(data + 8344);
    if (name == "__iob_func") return value(data + 8448);
    if (name == "__acrt_iob_func") return value(a <= 2 ? data + 8448 + a * 64 : 0);
    if (name == "getenv" || name == "_wgetenv") return value(0);
    if (name == "malloc") return value(reserve(a));
    if (name == "calloc") {
        Word size = arg(1);
        return value(size && a > HeapBytes / size ? 0 : reserve(a * size));
    }
    if (name == "free") {
        if (a && !release(a)) return fail("Invalid CRT heap block");
        return value(0);
    }
    if (name == "realloc") return value(resizeBlock(a, arg(1)));
    if (name == "_msize") return value(lengthOf(a));
    if (name == "memset" || name == "memcpy" || name == "memmove" || name == "memcmp" || name == "memchr") {
        Word b = arg(1), n = arg(2);
        if (n > MaxImage) return fail("CRT memory operation too large");
        if (!n) return value(name == "memcmp" || name == "memchr" ? 0 : a);
        bool compare = name == "memcmp", search = name == "memchr";
        auto* first = span(a, n, compare || search ? Read : Write);
        if (!first) return true;
        work += n;
        if (name == "memset") memset(first, int(b & 255), size_t(n));
        else if (search) {
            for (unsigned i = 0; i < n; ++i)
                if (first[i] == Byte(b)) return value(a + i);
            return value(0);
        } else {
            auto* second = span(b, n);
            if (!second) return true;
            if (compare) return value(memcmp(first, second, size_t(n)));
            memmove(first, second, size_t(n));
        }
        return value(a);
    }
    if (name == "strlen" || name == "wcslen" || name == "strnlen" || name == "wcsnlen") {
        bool wide = name[0] == 'w';
        unsigned n = name[3] == 'n' ? unsigned(std::min(Word(MaxString), arg(1))) : MaxString;
        string s = text(a, wide, n);
        return value(wide ? encodeWide(s).size() / 2 : s.size());
    }
    if (name == "strncpy" || name == "wcsncpy") {
        bool wide = name[0] == 'w';
        if (arg(2) > MaxOutput) return fail("String copy too large");
        unsigned n = unsigned(arg(2));
        if (!n) return value(a);
        unsigned bytes = n * (wide ? 2 : 1);
        string input = text(arg(1), wide, n);
        if (wide) input = encodeWide(input);
        if (auto* dest = span(a, bytes, Write)) {
            size_t used = std::min(size_t(bytes), input.size());
            memcpy(dest, input.data(), used);
            memset(dest + used, 0, bytes - used);
        }
        return value(a);
    }
    if (name == "strcpy" || name == "wcscpy" || name == "strcat" || name == "wcscat") {
        bool wide = name[0] == 'w';
        string s = name[4] == 'a' ? text(a, wide) : string();
        s += text(arg(1), wide);
        putText(a, s, wide, MaxOutput);
        return value(a);
    }
    if (name == "strcmp" || name == "wcscmp" || name == "strncmp" || name == "wcsncmp" ||
        name == "_stricmp" || name == "_wcsicmp") {
        bool wide = name[0] == 'w' || name[1] == 'w';
        unsigned n = name[3] == 'n' ? unsigned(std::min(Word(MaxString), arg(2))) : MaxString;
        string s = text(a, wide, n), t = text(arg(1), wide, n);
        if (name[0] == '_') { s = lower(s); t = lower(t); }
        return value(s == t ? 0 : s < t ? -1 : 1);
    }
    if (name == "strchr" || name == "strrchr" || name == "strstr") {
        string s = text(a, false);
        size_t found;
        if (name == "strstr") found = s.find(text(arg(1), false));
        else if (!Byte(arg(1))) found = s.size();
        else found = name == "strchr" ? s.find(char(arg(1))) : s.rfind(char(arg(1)));
        return value(found == string::npos ? 0 : a + found);
    }
    if (name == "_strdup" || name == "strdup" || name == "_wcsdup") {
        bool wide = name == "_wcsdup";
        return value(allocateText(text(a, wide), wide));
    }
    if (name == "atoi" || name == "atol" || name == "_wtoi" || name == "_wtol")
        return value(uint32_t(std::strtol(text(a, name[0] == '_').c_str(), nullptr, 10)));
    if (name == "strspn" || name == "strcspn") {
        bool set[256] = {};
        for (unsigned char c : text(arg(1), false)) set[c] = true;
        size_t n = 0;
        for (unsigned char c : text(a, false)) {
            if (set[c] != (name == "strspn")) break;
            ++n;
        }
        return value(n);
    }
    if (name == "_open_osfhandle") {
        auto* file = handle(a);
        if (!file) return value(0xffffffff);
        file->binary = (arg(1) & 0x8000) != 0;
        return value(a);
    }
    if (name == "_fdopen") return value(handle(a) ? a : 0);
    if (name == "isspace") return value(a == ' ' || (a >= 9 && a <= 13));
    if (name.starts_with("is")) {
        unsigned c = unsigned(a);
        bool upper = c >= 'A' && c <= 'Z', lower = c >= 'a' && c <= 'z', digit = c >= '0' && c <= '9';
        if (name == "isalpha") return value(upper || lower);
        if (name == "isalnum") return value(upper || lower || digit);
        if (name == "isdigit") return value(digit);
        if (name == "isupper") return value(upper);
        if (name == "islower") return value(lower);
        if (name == "isxdigit") return value(digit || (upper && c <= 'F') || (lower && c <= 'f'));
        if (name == "isprint") return value(c >= 32 && c <= 126);
        if (name == "isgraph") return value(c >= 33 && c <= 126);
        if (name == "ispunct") return value(c >= 33 && c <= 126 && !upper && !lower && !digit);
        if (name == "iscntrl") return value(c < 32 || c == 127);
    }
    // MSVC i386 intrinsics bypass the usual stack argument slots.
    if (!info.x64 && name == "_CIatan2") {
        double x = cpu.fp[cpu.fpTop];
        cpu.fpTop = (cpu.fpTop + 1) & 7;
        cpu.fp[cpu.fpTop] = std::atan2(cpu.fp[cpu.fpTop], x);
        return value(0);
    }
    if (!info.x64 && name == "_libm_sse2_atan_precise") {
        double x;
        memcpy(&x, &cpu.xmm[0].lo, 8);
        x = std::atan(x);
        memcpy(&cpu.xmm[0].lo, &x, 8);
        return value(0);
    }
    if (name == "sqrtf" || name == "sqrt" || name == "atof" || name == "roundf" || name == "round" ||
        name == "floorf" || name == "floor" || name == "ceilf" || name == "ceil" || name == "cosf" ||
        name == "cos" || name == "sinf" || name == "sin" || name == "fabs" || name == "fabsf" ||
        name == "atan" || name == "atanf" || name == "atan2" || name == "atan2f" ||
        name == "acos" || name == "acosf" || name == "asin" || name == "asinf" ||
        name == "tan" || name == "tanf" || name == "pow" || name == "powf" ||
        name == "log" || name == "logf" || name == "exp" || name == "expf" ||
        name == "fmod" || name == "fmodf") {
        bool single = name.back() == 'f' && name != "atof";
        double x = 0;
        if (name == "atof") x = std::strtod(text(a, false).c_str(), nullptr);
        else {
            auto number = [&](unsigned i) {
                unsigned width = single ? 4 : 8;
                Word bits = info.x64 ? cpu.xmm[i].lo : read(cpu.r[SP] + 4 + i * width, width);
                if (single) { float f; memcpy(&f, &bits, 4); return double(f); }
                double d;
                memcpy(&d, &bits, 8);
                return d;
            };
            x = number(0);
            if (name.find("sqrt") == 0) x = std::sqrt(x);
            else if (name.starts_with("atan2")) x = std::atan2(x, number(1));
            else if (name.starts_with("atan")) x = std::atan(x);
            else if (name.starts_with("acos")) x = std::acos(x);
            else if (name.starts_with("asin")) x = std::asin(x);
            else if (name.starts_with("tan")) x = std::tan(x);
            else if (name.starts_with("pow")) x = std::pow(x, number(1));
            else if (name.starts_with("fmod")) x = std::fmod(x, number(1));
            else if (name.starts_with("log")) x = std::log(x);
            else if (name.starts_with("exp")) x = std::exp(x);
            else if (name.find("sin") == 0) x = std::sin(x);
            else if (name.find("cos") == 0) x = std::cos(x);
            else if (name.find("floor") == 0) x = std::floor(x);
            else if (name.find("ceil") == 0) x = std::ceil(x);
            else if (name.find("fabs") == 0) x = std::fabs(x);
            else x = std::round(x);
        }
        if (info.x64) {
            if (single) { float f = float(x); memcpy(&cpu.xmm[0].lo, &f, 4); }
            else memcpy(&cpu.xmm[0].lo, &x, 8);
        } else {
            cpu.fpTop = (cpu.fpTop + 7) & 7;
            cpu.fp[cpu.fpTop] = x;
        }
        return value(0);
    }
    if (name == "toupper") return value(a >= 'a' && a <= 'z' ? a - 32 : a);
    if (name == "tolower") return value(a >= 'A' && a <= 'Z' ? a + 32 : a);
    if (name == "srand") { randomSeed = unsigned(a); return value(0); }
    if (name == "rand") { randomSeed = randomSeed * 214013u + 2531011u; return value((randomSeed >> 16) & 32767); }
    if (name == "clock") return value(uint32_t(ticks - start));
    if (name == "time" || name == "_time64" || name == "_time32") {
        Word now = Word(std::time(nullptr));
        if (a) write(a, name == "_time32" ? 4 : name == "_time64" ? 8 : ptr(), now);
        if (!info.x64 && name == "_time64") cpu.r[DX] = now >> 32;
        return value(now);
    }
    if (name == "puts" || name == "_putws" || name == "fputs" || name == "fputws") {
        bool wide = name == "_putws" || name == "fputws";
        string s = text(a, wide);
        if (name[0] != 'f') s += '\n';
        print(s);
        return value(0);
    }
    if (name == "putchar" || name == "fputc" || name == "_putch") {
        print(string(1, char(a)));
        return value(a & 255);
    }
    if (name == "printf" || name == "wprintf" || name == "vprintf" || name == "vwprintf" ||
        name == "fprintf" || name == "fwprintf" || name == "vfprintf" || name == "vfwprintf") {
        bool wide = name.find('w') != string::npos;
        bool list = name[0] == 'v';
        unsigned i = name[unsigned(list)] == 'f' ? 1 : 0;
        string s = format(arg(i), wide, i + 1, list ? arg(i + 1) : 0);
        print(s);
        return value(wide ? encodeWide(s).size() / 2 : s.size());
    }
    if (name == "sprintf" || name == "vsprintf" || name == "snprintf" || name == "_snprintf" ||
        name == "_vsnprintf" || name == "vsnprintf" || name == "sprintf_s" || name == "swprintf") {
        bool sized = name != "sprintf" && name != "vsprintf";
        unsigned f = sized ? 2 : 1;
        bool wide = name == "swprintf";
        string s = format(arg(f), wide, f + 1, name.find('v') != string::npos ? arg(f + 1) : 0);
        putText(a, s, wide, sized ? unsigned(arg(1)) : MaxOutput + 1);
        return value(wide ? encodeWide(s).size() / 2 : s.size());
    }
    if (name == "__stdio_common_vfprintf" || name == "__stdio_common_vfwprintf") {
        unsigned i = info.x64 ? 2 : 3;
        string s = format(arg(i), name.find('w') != string::npos, 0, arg(i + 2));
        print(s);
        return value(s.size());
    }
    if (name == "__stdio_common_vsprintf" || name == "__stdio_common_vswprintf") {
        bool wide = name == "__stdio_common_vswprintf";
        unsigned i = info.x64 ? 1 : 2;
        Word dest = arg(i), size = arg(i + 1);
        string s = format(arg(i + 2), wide, 0, arg(i + 4));
        if (dest && size) putText(dest, s, wide, unsigned(std::min(size, Word(MaxOutput) + 1)));
        return value(wide ? encodeWide(s).size() / 2 : s.size());
    }
    if (name.find("scanf") != string::npos) return scan(name, result);
    if (name == "fflush") return value(0); // Output is always unbuffered.
    if (name == "getchar" || name == "_getch" || name == "fgetc" || name == "fgets") {
        if (input.empty() && !eof && state == State::Running) { state = State::Input; return true; }
        if (name == "fgets") {
            if (input.empty() || signed32(arg(1)) <= 0) return value(0);
            if (input.size() >= 2 && input[input.size() - 2] == '\r') input.erase(input.size() - 2, 1);
            unsigned n = putText(a, input, false, unsigned(arg(1)));
            input.erase(0, n);
            return value(a);
        }
        if (input.empty()) return value(0xffffffff);
        if (input[0] == '\r' && input.size() >= 2 && input[1] == '\n') input.erase(0, 1);
        unsigned ch = Byte(input[0]);
        input.erase(0, 1);
        return value(ch);
    }
    return false;
}
}
