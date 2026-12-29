#include "engine.h"

namespace wincompat
{
namespace
{
bool space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
}

// Parse a single CRT request. When the next token hasn't arrived, keep
// the complete pending request so a second input line resumes it in place.
bool Process::scan(const string& name, Word& result)
{
    bool common = name.find("__stdio_common_") == 0;
    bool wide = name.find('w') != string::npos;
    unsigned fmt = 0;
    Word list = 0;
    bool memory = false;
    if (name == "scanf" || name == "wscanf" || name == "vscanf" || name == "vwscanf") {
        if (name[0] == 'v') list = arg(1);
    } else if (name == "sscanf" || name == "swscanf" || name == "vsscanf" || name == "vswscanf") {
        memory = true;
        fmt = 1;
        if (name[0] == 'v') list = arg(2);
    } else if (name == "fscanf" || name == "fwscanf" || name == "vfscanf" || name == "vfwscanf") {
        fmt = 1;
        if (name[0] == 'v') list = arg(2);
    } else if (name == "__stdio_common_vfscanf" || name == "__stdio_common_vfwscanf" ||
               name == "__stdio_common_vsscanf" || name == "__stdio_common_vswscanf") {
        memory = name.find("_vs") != string::npos;
        fmt = (info.x64 ? 1 : 2) + (memory ? 2 : 1);
        list = arg(fmt + 2);
    } else return false;

    bool secure = common && (arg(0) & 1);
    string format = text(arg(fmt), wide);
    string buffer;
    if (memory) {
        unsigned first = common ? (info.x64 ? 1 : 2) : 0;
        Word n = common ? arg(first + 1) : MaxString;
        buffer = text(arg(first), wide, unsigned(std::min(n, Word(MaxString))));
    }
    const string& source = memory ? buffer : input;
    unsigned next = fmt + 1;
    auto parameter = [&]() {
        if (!list) return arg(next++);
        Word v = pointer(list);
        list += ptr();
        return v;
    };
    size_t pos = 0;
    unsigned assigned = 0;
    bool incomplete = false;
    auto whitespace = [&]() { while (pos < source.size() && space(source[pos])) ++pos; };
    for (size_t i = 0; i < format.size() && state == State::Running; ++i) {
        if (space(format[i])) { whitespace(); continue; }
        if (format[i] != '%' || (i + 1 < format.size() && format[i + 1] == '%')) {
            if (format[i] == '%') ++i;
            if (pos == source.size()) { incomplete = true; break; }
            if (source[pos] != format[i]) break;
            ++pos;
            continue;
        }
        ++i;
        bool skip = i < format.size() && format[i] == '*';
        if (skip) ++i;
        unsigned width = 0, bytes = 4;
        while (i < format.size() && format[i] >= '0' && format[i] <= '9')
            width = std::min(MaxString, width * 10 + unsigned(format[i++] - '0'));
        bool longValue = false, longString = wide;
        if (i < format.size() && format[i] == 'h') {
            bytes = 2;
            longString = false;
            if (++i < format.size() && format[i] == 'h') { ++i; bytes = 1; }
        } else if (i < format.size() && format[i] == 'l') {
            longValue = longString = true;
            if (++i < format.size() && format[i] == 'l') { ++i; bytes = 8; }
        } else if (i < format.size() && format[i] == 'z') {
            ++i;
            bytes = ptr();
        } else if (format.compare(i, 3, "I64") == 0) {
            i += 3;
            bytes = 8;
        }
        if (i >= format.size()) return fail("Incomplete input format");
        char type = format[i];
        if (type == 'n') {
            if (!skip) write(parameter(), bytes, wide ? encodeWide(source.substr(0, pos)).size() / 2 : pos);
            continue;
        }
        if (type != 'c' && type != 'C') whitespace();
        if (pos >= source.size()) { incomplete = true; break; }
        bool array = type == 's' || type == 'S' || type == 'c' || type == 'C';
        if (array) {
            bool character = type == 'c' || type == 'C';
            if (type == 'S' || type == 'C') longString = !wide;
            if (!width) width = character ? 1 : MaxString;
            size_t start = pos;
            while (pos < source.size() && pos - start < width && (character || !space(source[pos]))) ++pos;
            if (character && pos - start < width) { incomplete = true; break; }
            if (!skip) {
                Word dest = parameter();
                unsigned capacity = secure ? unsigned(parameter()) : MaxString + 1;
                string value = source.substr(start, pos - start);
                size_t units = longString ? encodeWide(value).size() / 2 : value.size();
                if (units + unsigned(!character) > capacity) break;
                putText(dest, value, longString, capacity, !character);
            }
        } else {
            if (!width) width = 512;
            string token = source.substr(pos, std::min(width, 4096u));
            char* end = nullptr;
            Word value = 0;
            if (type == 'd' || type == 'i') value = Word(std::strtoll(token.c_str(), &end, type == 'd' ? 10 : 0));
            else if (type == 'u' || type == 'o' || type == 'x' || type == 'X' || type == 'p') {
                if (type == 'p') bytes = ptr();
                value = std::strtoull(token.c_str(), &end, type == 'u' ? 10 : type == 'o' ? 8 : 16);
            } else if (type == 'f' || type == 'e' || type == 'g' || type == 'F' || type == 'E' || type == 'G') {
                double x = std::strtod(token.c_str(), &end);
                bytes = longValue ? 8 : 4;
                if (longValue) memcpy(&value, &x, 8);
                else {
                    float f = float(x);
                    memcpy(&value, &f, 4);
                }
            } else return fail("Unsupported input format directive");
            if (end == token.c_str()) break;
            pos += size_t(end - token.c_str());
            if (!skip) write(parameter(), bytes, value);
        }
        if (!skip) ++assigned;
    }
    if (incomplete && !memory && !eof && state == State::Running) {
        state = State::Input;
        return true;
    }
    if (!memory) input.erase(0, pos);
    result = incomplete && !assigned ? 0xffffffffu : assigned;
    return true;
}
}
