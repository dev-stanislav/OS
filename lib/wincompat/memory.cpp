#include "engine.h"

namespace wincompat
{
string hex(Word x)
{
    char buffer[19];
    char* at = buffer + sizeof buffer;
    *--at = 0;
    do {
        *--at = "0123456789ABCDEF"[x & 15];
        x >>= 4;
    } while (x);
    *--at = 'x';
    *--at = '0';
    return at;
}

string lower(string s)
{
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

bool Process::fail(const string& reason)
{
    if (state != State::Error) {
        error = reason;
        if (image.contains(cpu.ip)) error += " (RVA " + hex(cpu.ip - image.base) + ")";
        state = State::Error;
    }
    return false;
}

Byte* Process::span(Word a, Word n, unsigned access)
{
    if (image.contains(a, n) && n) {
        const Word offset = a - image.base;
        const unsigned end = unsigned((offset + n - 1) >> 12);
        for (unsigned i = unsigned(offset >> 12); i <= end; ++i) {
            if ((pages[i] & access) != access) {
                fail("Section does not allow this operation at " + hex(a));
                return nullptr;
            }
        }
        return image.data + offset;
    }
    if (access != Execute && n) {
        if (stack.contains(a, n)) return stack.data + (a - stack.base);
        if (heap.contains(a, n) && a - heap.base + n <= usedHeap) return heap.data + (a - heap.base);
        if (environment.contains(a, n)) return environment.data + (a - environment.base);
    }
    fail("Invalid virtual address " + hex(a));
    return nullptr;
}

Word Process::read(Word a, unsigned n, unsigned access)
{
    Word value = 0;
    if (n > sizeof value) {
        fail("Invalid operand width");
        return 0;
    }
    if (Byte* p = span(a, n, access)) memcpy(&value, p, n);
    return value;
}

void Process::write(Word a, unsigned n, Word x)
{
    if (n > sizeof x) {
        fail("Invalid operand width");
        return;
    }
    if (Byte* p = span(a, n, Write)) memcpy(p, &x, n);
}

Word Process::reserve(Word bytes)
{
    if (bytes > heap.size) return 0;
    unsigned size = bytes ? (bytes + 15) & ~15u : 16;
    for (auto& block : blocks) {
        if (!block.free || block.size < size) continue;
        block.free = false;
        memset(heap.data + block.offset, 0, block.size);
        return heap.base + block.offset;
    }
    if (size > heap.size - usedHeap || blocks.size() >= 8192) return 0;
    blocks.push_back({usedHeap, size});
    usedHeap += size;
    return heap.base + usedHeap - size;
}

Word Process::resizeBlock(Word a, Word bytes)
{
    if (!a) return reserve(bytes);
    Word previous = lengthOf(a);
    if (!previous || bytes > heap.size) return 0;
    if (!bytes) { release(a); return 0; }
    if (bytes <= previous) return a;
    Word result = reserve(bytes);
    if (result) {
        memcpy(heap.data + (result - heap.base), heap.data + (a - heap.base), size_t(previous));
        release(a);
    }
    return result;
}

bool Process::release(Word a)
{
    for (auto& block : blocks)
        if (heap.base + block.offset == a && !block.free) {
            block.free = true;
            return true;
        }
    return false;
}

Word Process::lengthOf(Word a) const
{
    for (const auto& b : blocks)
        if (heap.base + b.offset == a && !b.free) return b.size;
    return 0;
}

namespace
{
void utf8(string& out, uint32_t u)
{
    if (u < 128) out += char(u);
    else {
        if (u < 2048) out += char(0xc0 | (u >> 6));
        else {
            if (u < 65536) out += char(0xe0 | (u >> 12));
            else {
                out += char(0xf0 | (u >> 18));
                out += char(0x80 | ((u >> 12) & 63));
            }
            out += char(0x80 | ((u >> 6) & 63));
        }
        out += char(0x80 | (u & 63));
    }
}
}

string decodeWide(string_view raw)
{
    string out;
    auto unit = [&](size_t i) { return Byte(raw[i]) | (unsigned(Byte(raw[i + 1])) << 8); };
    for (size_t i = 0; i + 1 < raw.size(); i += 2) {
        unsigned u = unit(i);
        if (u >= 0xd800 && u < 0xdc00 && i + 3 < raw.size() && (unit(i + 2) & 0xfc00) == 0xdc00) {
            u = 0x10000 + ((u - 0xd800) << 10) + (unit(i + 2) - 0xdc00);
            i += 2;
        } else if (u >= 0xd800 && u < 0xe000) u = 0xfffd;
        utf8(out, u);
    }
    return out;
}

string encodeWide(string_view s)
{
    string out;
    auto emit = [&](unsigned u) {
        out += char(u);
        out += char(u >> 8);
    };
    for (size_t i = 0; i < s.size();) {
        unsigned c = Byte(s[i++]);
        if (c >= 128) {
            unsigned n = c >= 0xc2 && c < 0xf5 ? (c < 224 ? 1 : c < 240 ? 2 : 3) : 0;
            unsigned min = n == 1 ? 128 : n == 2 ? 2048 : 65536;
            c &= 0x3f >> n;
            while (n && i < s.size() && (Byte(s[i]) & 192) == 128) {
                c = (c << 6) | (Byte(s[i++]) & 63);
                --n;
            }
            if (n || c < min || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = 0xfffd;
        }
        if (c >= 65536) {
            c -= 65536;
            emit(0xd800 | (c >> 10));
            c = 0xdc00 | (c & 1023);
        }
        emit(c);
    }
    return out;
}

string Process::text(Word a, bool wide, unsigned limit, bool counted)
{
    if (!a) return {};
    string result;
    unsigned size = wide ? 2 : 1;
    if (limit > MaxOutput) {
        fail("String exceeds the application limit");
        return {};
    }
    if (counted && limit) {
        auto* bytes = span(a, limit * size);
        if (!bytes) return {};
        result.assign(reinterpret_cast<const char*>(bytes), limit * size);
    } else {
        for (unsigned i = 0; i < limit; ++i) {
            unsigned unit = unsigned(read(a + Word(i) * size, size));
            if (!unit) break;
            result += char(unit);
            if (wide) result += char(unit >> 8);
        }
    }
    return wide ? decodeWide(result) : result;
}

unsigned Process::putText(Word a, const string& s, bool wide, unsigned capacity, bool terminate)
{
    unsigned unit = wide ? 2 : 1;
    if (!capacity) return 0;
    string encoded;
    if (wide) encoded = encodeWide(s);
    const auto& raw = wide ? encoded : s;
    unsigned count = std::min(unsigned(raw.size() / unit), capacity - unsigned(terminate));
    if (wide && count && (Byte(raw[count * 2 - 1]) & 0xfc) == 0xd8) --count;
    unsigned size = (count + unsigned(terminate)) * unit;
    if (!size) return 0;
    auto* destination = span(a, size, Write);
    if (!destination) return 0;
    memcpy(destination, raw.data(), count * unit);
    if (terminate) memset(destination + count * unit, 0, unit);
    return count;
}

Word Process::allocateText(const string& s, bool wide)
{
    unsigned unit = wide ? 2 : 1;
    if (s.size() > MaxOutput) return 0;
    Word a = reserve((unsigned(s.size()) + 1) * unit);
    if (a) putText(a, s, wide, unsigned(s.size()) + 1);
    return a;
}

void Process::print(const string& s)
{
    if (s.size() > MaxOutput - output.size()) {
        fail("Output limit reached (256 KiB)");
        return;
    }
    for (char c : s) {
        // Console output must never become terminal control sequences.
        if (c == '\n' || c == '\t' || (Byte(c) >= 32 && Byte(c) != 127)) output += c;
    }
}

void Process::push(Word value, unsigned bytes)
{
    if (!bytes) bytes = ptr();
    cpu.r[SP] = trim(cpu.r[SP] - bytes);
    write(cpu.r[SP], bytes, value);
}

Word Process::pop(unsigned bytes)
{
    if (!bytes) bytes = ptr();
    auto value = read(cpu.r[SP], bytes);
    cpu.r[SP] = trim(cpu.r[SP] + bytes);
    return value;
}
}
