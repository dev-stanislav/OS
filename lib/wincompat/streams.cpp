#include "engine.h"

namespace wincompat
{
// CRT streams and kernel32 handles refer to the same private drive.
bool Process::streamCall(const string& name, Word& result)
{
    auto value = [&](Word v) { result = v; return true; };
    if (name == "fopen" || name == "_wfopen" || name == "fopen_s" || name == "_wfopen_s") {
        bool wide = name[0] == '_', secure = name.back() == 's';
        string path = text(arg(secure), wide, 512), mode = text(arg(secure + 1), wide, 20);
        if (mode.empty() || (mode[0] != 'r' && mode[0] != 'w' && mode[0] != 'a')) return value(secure ? 22 : 0);
        unsigned access = mode.find('+') != string::npos ? 3 : mode[0] == 'r' ? 1 : 2;
        unsigned disposition = mode[0] == 'r' ? 3 : mode[0] == 'a' ? 4 : mode.find('x') != string::npos ? 1 : 2;
        Word id = openFile(path, access, disposition);
        if (auto* h = handle(id)) {
            h->append = mode[0] == 'a';
            h->binary = mode.find('b') != string::npos ||
                        (mode.find('t') == string::npos && read(environment.base + 8312, 4) == 0x8000);
            if (h->append) h->offset = unsigned(files[h->file].bytes.size());
        } else write(environment.base + 8344, 4, lastError == 2 ? 2 : 13);
        if (!secure) return value(id);
        setPointer(arg(0), id);
        return value(id ? 0 : lastError == 2 ? 2 : 13);
    }
    if (name == "remove" || name == "_wremove" || name == "_unlink" || name == "_wunlink")
        return value(removeFile(text(arg(0), name.find("_w") == 0, 512)) ? 0 : -1);
    bool common = name == "__stdio_common_vfprintf" || name == "__stdio_common_vfwprintf";
    unsigned which = name == "fwrite" || name == "fread" ? 3 : name == "fgets" ? 2 :
                     name == "fputs" || name == "fputc" || name == "putc" ? 1 : common ? (info.x64 ? 1 : 2) : 0;
    auto* stream = handle(arg(which));
    if (!stream) return false;
    auto& h = *stream;
    auto& bytes = files[h.file].bytes;
    if (name == "fclose") { h = {}; return value(0); }
    if (name == "fflush") return value(0);
    if (name == "feof") return value(h.end);
    if (name == "clearerr") { h.end = false; return value(0); }
    if (name == "ftell" || name == "_ftelli64") {
        if (name == "_ftelli64" && !info.x64) cpu.r[DX] = 0;
        return value(h.offset);
    }
    if (name == "rewind") { h.end = false; h.offset = 0; return value(0); }
    if (name == "fseek" || name == "_fseeki64") {
        bool large = name == "_fseeki64";
        Word offset = extend(arg(1), 32);
        if (large) offset = info.x64 ? arg(1) : uint32_t(arg(1)) | (arg(2) << 32);
        unsigned method = unsigned(arg(large && !info.x64 ? 3 : 2));
        if (method == 1) offset += h.offset;
        if (method == 2) offset += bytes.size();
        if (method > 2 || offset > MaxStorage) return value(-1);
        h.offset = unsigned(offset);
        h.end = false;
        return value(0);
    }
    auto output = [&](string_view data) {
        if (h.binary || data.find('\n') == string_view::npos) return writeFile(h, data);
        string converted;
        for (char ch : data) {
            if (ch == '\n') converted += '\r';
            converted += ch;
        }
        return writeFile(h, converted);
    };
    auto input = [&]() -> int {
        if (!h.read || h.offset >= bytes.size()) { h.end = true; return -1; }
        int ch = Byte(bytes[h.offset++]);
        if (!h.binary && ch == '\r' && h.offset < bytes.size() && bytes[h.offset] == '\n') {
            ++h.offset;
            return '\n';
        }
        return ch;
    };
    if (name == "fwrite" || name == "fread") {
        Word width = arg(1), count = arg(2);
        if (!count || !width || width > MaxStorage / count) return value(0);
        unsigned n = unsigned(width * count);
        if (name == "fread") {
            if (h.binary) return value(readFile(h, arg(0), n) / width);
            Byte* target = span(arg(0), n, Write);
            if (!target) return true;
            unsigned i = 0;
            for (; i < n; ++i) {
                int ch = input();
                if (ch < 0) break;
                target[i] = Byte(ch);
            }
            work += i;
            return value(i / width);
        }
        auto* data = span(arg(0), n);
        return value(data && output(string_view(reinterpret_cast<const char*>(data), n)) ? count : 0);
    }
    if (name == "fgetc" || name == "getc") return value(input());
    if (name == "fgets") {
        int max = signed32(arg(1));
        if (max < 1) return value(0);
        string line;
        while (line.size() < std::min(unsigned(max - 1), MaxString)) {
            int ch = input();
            if (ch < 0) break;
            line += char(ch);
            if (ch == '\n') break;
        }
        if (line.empty() && max > 1) return value(0);
        putText(arg(0), line, false, unsigned(max));
        return value(arg(0));
    }
    if (name == "fputc" || name == "putc") {
        Byte ch = Byte(arg(0));
        return value(output(string(1, char(ch))) ? int(ch) : -1);
    }
    if (name == "fputs") return value(output(text(arg(0), false)) ? 0 : -1);
    if (name == "fprintf" || name == "vfprintf" || common) {
        bool wide = name == "__stdio_common_vfwprintf";
        unsigned fmt = which + 1;
        Word list = common ? arg(fmt + 2) : name == "vfprintf" ? arg(2) : 0;
        string s = format(arg(fmt), wide, fmt + 1, list);
        return value(output(s) ? int(s.size()) : -1);
    }
    return false;
}
}
