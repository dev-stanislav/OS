#include "decoder.h"
#include <cmath>

namespace wincompat
{
namespace
{
Word lane(Vec128 v, unsigned i, unsigned w)
{
    unsigned shift = i * w;
    return ((shift < 64 ? v.lo : v.hi) >> (shift & 63)) & mask(w);
}

void replace(Vec128& v, unsigned i, unsigned w, Word x)
{
    unsigned shift = i * w;
    Word& dest = shift < 64 ? v.lo : v.hi;
    dest = (dest & ~(mask(w) << (shift & 63))) | ((x & mask(w)) << (shift & 63));
}

double real(Word value, unsigned w)
{
    if (w == 32) {
        float f;
        memcpy(&f, &value, 4);
        return f;
    }
    double d;
    memcpy(&d, &value, 8);
    return d;
}

Word binary(double d, unsigned w)
{
    Word bits = 0;
    if (w == 32) {
        float f = float(d);
        memcpy(&bits, &f, 4);
    } else memcpy(&bits, &d, 8);
    return bits;
}
}

bool Decoder::vectorOp(unsigned op)
{
    auto a = decode();
    auto& dest = c.xmm[reg];
    auto& src = c.xmm[a.index];
    auto load = [&](unsigned n) {
        if (a.direct) return src;
        Vec128 v;
        if (auto* bytes = p.span(addr(a), n)) memcpy(&v, bytes, n);
        return v;
    };
    auto store = [&](Vec128 v, unsigned n) {
        if (a.direct) memcpy(&src, &v, n);
        else if (auto* bytes = p.span(addr(a), n, Process::Write)) memcpy(bytes, &v, n);
    };
    const bool scalar = rep == 0xf2 || rep == 0xf3;
    const unsigned w = (small || rep == 0xf2) ? 64 : 32;
    const unsigned integer = bits == 64 ? 64 : 32;
    switch (op) {
    case 0x10: case 0x28: case 0x6f:
        if (op == 0x6f && !small && rep != 0xf3) return false;
        if (op == 0x10 && scalar) {
            Vec128 v = load(w / 8);
            if (!a.direct) dest = {};
            replace(dest, 0, w, v.lo);
        } else dest = load(16);
        return true;
    case 0x11: case 0x29: case 0x7f: case 0x2b: case 0xe7:
        if ((op == 0x7f || op == 0xe7) && !small && rep != 0xf3) return false;
        store(dest, op == 0x11 && scalar ? w / 8 : 16);
        return true;
    case 0x12:
        if (rep == 0xf2) dest.lo = dest.hi = load(8).lo;
        else if (rep == 0xf3) {
            Vec128 x = load(16);
            for (unsigned i = 0; i < 4; ++i) replace(dest, i, 32, lane(x, i & 2, 32));
        } else dest.lo = a.direct ? src.hi : load(8).lo;
        return true;
    case 0x13: case 0x17:
        if (a.direct) return false;
        store({op == 0x13 ? dest.lo : dest.hi, 0}, 8);
        return true;
    case 0x16:
        if (rep == 0xf3) {
            Vec128 x = load(16);
            for (unsigned i = 0; i < 4; ++i) replace(dest, i, 32, lane(x, i | 1, 32));
        } else dest.hi = load(8).lo;
        return true;
    case 0x6e:
        if (!small) return false;
        dest = {get(a, integer), 0};
        return true;
    case 0x7e:
        if (rep == 0xf3) dest = {load(8).lo, 0};
        else if (small) put(a, integer, dest.lo);
        else return false;
        return true;
    case 0xd6:
        if (!small) return false;
        store({dest.lo, 0}, a.direct ? 16 : 8);
        return true;
    case 0x2a:
        if (!scalar) return false;
        replace(dest, 0, w, binary(double(int64_t(extend(get(a, integer), integer))), w));
        return true;
    case 0x2c: case 0x2d: {
        if (!scalar) return false;
        double x = real(load(w / 8).lo, w);
        x = op == 0x2c ? std::trunc(x) : std::nearbyint(x);
        Word limit = sign(integer);
        setReg(reg, integer, x >= -double(limit) && x < double(limit) ? Word(int64_t(x)) : limit);
        return true;
    }
    case 0x2e: case 0x2f: {
        double x = real(dest.lo, w), y = real(load(w / 8).lo, w);
        bool unordered = std::isnan(x) || std::isnan(y);
        c.set(CF, unordered || x < y);
        c.set(ZF, unordered || x == y);
        c.set(PF, unordered);
        c.flags &= ~(OF | SF | AF);
        return true;
    }
    case 0xc2: { // CMPPS, CMPPD, CMPSS, CMPSD
        unsigned condition = byte() & 7;
        Vec128 v = load(scalar ? w / 8 : 16);
        for (unsigned i = 0; i < (scalar ? 1 : 128 / w); ++i) {
            double x = real(lane(dest, i, w), w), y = real(lane(v, i, w), w);
            bool match = (condition & 3) == 0 ? x == y : (condition & 3) == 1 ? x < y :
                         (condition & 3) == 2 ? x <= y : std::isnan(x) || std::isnan(y);
            replace(dest, i, w, match != (condition >= 4) ? mask(w) : 0);
        }
        return true;
    }
    case 0x50: case 0xd7: {
        if (!a.direct) return false;
        Word x = 0;
        unsigned width = op == 0xd7 ? 8 : w;
        for (unsigned i = 0; i < 128 / width; ++i) x |= (lane(src, i, width) >> (width - 1)) << i;
        setReg(reg, 32, x);
        return true;
    }
    case 0x54: case 0x55: case 0x56: case 0x57: case 0xdb: case 0xdf: case 0xeb: case 0xef: {
        Vec128 v = load(16);
        auto logic = [&](Word x, Word y) {
            if (op == 0x54 || op == 0xdb) return x & y;
            if (op == 0x55 || op == 0xdf) return ~x & y;
            if (op == 0x56 || op == 0xeb) return x | y;
            return x ^ y;
        };
        dest = {logic(dest.lo, v.lo), logic(dest.hi, v.hi)};
        return true;
    }
    case 0x51: case 0x58: case 0x59: case 0x5c: case 0x5d: case 0x5e: case 0x5f: {
        Vec128 v = load(scalar ? w / 8 : 16);
        for (unsigned i = 0; i < (scalar ? 1 : 128 / w); ++i) {
            double x = real(lane(dest, i, w), w), y = real(lane(v, i, w), w);
            if (op == 0x51) x = std::sqrt(y);
            if (op == 0x58) x += y;
            if (op == 0x59) x *= y;
            if (op == 0x5c) x -= y;
            if (op == 0x5d) x = x < y ? x : y;
            if (op == 0x5e) x /= y;
            if (op == 0x5f) x = x > y ? x : y;
            replace(dest, i, w, binary(x, w));
        }
        return true;
    }
    case 0x5a: {
        Vec128 v = load(scalar ? w / 8 : w / 4);
        if (!scalar) dest = {};
        for (unsigned i = 0; i < (scalar ? 1u : 2u); ++i) replace(dest, i, 96 - w, binary(real(lane(v, i, w), w), 96 - w));
        return true;
    }
    case 0x70: case 0xc6: {
        unsigned pattern = byte();
        Vec128 x = dest, y = load(16);
        if (op == 0x70 && scalar) { // PSHUFHW, PSHUFLW
            dest = y;
            unsigned start = rep == 0xf3 ? 4 : 0;
            for (unsigned i = 0; i < 4; ++i)
                replace(dest, start + i, 16, lane(y, start + ((pattern >> (2 * i)) & 3), 16));
            return true;
        }
        if (op == 0x70 && !small) return false;
        unsigned width = op == 0x70 ? 32 : w;
        unsigned unit = 128 / width == 2 ? 1 : 2;
        for (unsigned i = 0; i < 128 / width; ++i) {
            Vec128 v = op == 0x70 || i >= 64 / width ? y : x;
            replace(dest, i, width, lane(v, (pattern >> (i * unit)) & ((1u << unit) - 1), width));
        }
        return true;
    }
    case 0x71: case 0x72: case 0x73: {
        if (!a.direct || !small) return false;
        unsigned count = byte(), width = 16u << (op - 0x71);
        if (op == 0x73 && (group == 3 || group == 7)) {
            Vec128 old = src;
            src = {};
            for (unsigned i = 0; i + count < 16; ++i)
                replace(src, group == 3 ? i : i + count, 8, lane(old, group == 3 ? i + count : i, 8));
        } else {
            if (group != 2 && group != 4 && group != 6) return false;
            for (unsigned i = 0; i < 128 / width; ++i) {
                Word x = lane(src, i, width);
                if (group == 4) x = Word(int64_t(extend(x, width)) >> std::min(count, width - 1));
                else x = count >= width ? 0 : group == 2 ? x >> count : x << count;
                replace(src, i, width, x);
            }
        }
        return true;
    }
    case 0x14: case 0x15: case 0x60: case 0x61: case 0x62: case 0x68: case 0x69: case 0x6a: case 0x6c: case 0x6d: {
        Vec128 x = dest, y = load(16);
        unsigned width = op < 0x60 ? w : op >= 0x6c ? 64 : 8u << (op & 3);
        unsigned start = (op < 0x60 || op >= 0x6c ? op & 1 : op & 8) ? 64 / width : 0;
        for (unsigned i = 0; i < 128 / width; ++i) replace(dest, i, width, lane(i & 1 ? y : x, start + i / 2, width));
        return true;
    }
    case 0xc4: case 0xc5: {
        if (!small) return false;
        unsigned index = byte() & 7;
        if (op == 0xc4) replace(dest, index, 16, get(a, 16));
        else if (a.direct) setReg(reg, 32, lane(src, index, 16));
        else return false;
        return true;
    }
    case 0x5b: case 0xe6: {
        if (op == 0xe6 && !small && !scalar) return false;
        bool toFloat = op == 0x5b ? !small && !scalar : rep == 0xf3;
        unsigned width = op == 0x5b ? 32 : 64;
        Vec128 data = load(toFloat ? 512 / width : 16);
        dest = {};
        for (unsigned i = 0; i < 128 / width; ++i) {
            if (toFloat) replace(dest, i, width, binary(double(signed32(lane(data, i, 32))), width));
            else {
                double x = real(lane(data, i, width), width);
                bool truncate = op == 0xe6 ? small : rep == 0xf3;
                x = truncate ? std::trunc(x) : std::nearbyint(x);
                replace(dest, i, 32, x >= -2147483648.0 && x < 2147483648.0 ? Word(int64_t(x)) : 0x80000000);
            }
        }
        return true;
    }
    case 0xd1: case 0xd2: case 0xd3: case 0xe1: case 0xe2: case 0xf1: case 0xf2: case 0xf3: {
        if (!small) return false;
        Word count = load(16).lo;
        unsigned width = 8u << (op & 3);
        for (unsigned i = 0; i < 128 / width; ++i) {
            Word x = lane(dest, i, width);
            if (op == 0xe1 || op == 0xe2)
                x = Word(int64_t(extend(x, width)) >> std::min(count, Word(width - 1)));
            else x = count >= width ? 0 : op < 0xe0 ? x >> count : x << count;
            replace(dest, i, width, x);
        }
        return true;
    }
    case 0xf4: case 0xd5: case 0xe4: case 0xe5: {
        if (!small) return false;
        Vec128 v = load(16);
        if (op == 0xf4) {
            dest = {Word(uint32_t(dest.lo)) * uint32_t(v.lo), Word(uint32_t(dest.hi)) * uint32_t(v.hi)};
        } else for (unsigned i = 0; i < 8; ++i) {
            Word x = lane(dest, i, 16), y = lane(v, i, 16);
            Word result = op == 0xe5 ? extend(x, 16) * extend(y, 16) : x * y;
            replace(dest, i, 16, op == 0xd5 ? result : result >> 16);
        }
        return true;
    }
    case 0xda: case 0xde: case 0xea: case 0xee: { // PMINUB, PMAXUB, PMINSW, PMAXSW
        if (!small) return false;
        const unsigned width = op < 0xe0 ? 8 : 16;
        const Word bias = width == 16 ? sign(16) : 0;
        Vec128 v = load(16);
        for (unsigned i = 0; i < 128 / width; ++i) {
            Word x = lane(dest, i, width), y = lane(v, i, width);
            if (((x ^ bias) < (y ^ bias)) == bool(op & 4)) replace(dest, i, width, y);
        }
        return true;
    }
    case 0x63: case 0x67: case 0x6b: { // PACKSSWB, PACKUSWB, PACKSSDW
        if (!small) return false;
        const unsigned width = op == 0x6b ? 16 : 8;
        const int low = op == 0x67 ? 0 : -int(sign(width));
        const int high = op == 0x67 ? 255 : int(sign(width)) - 1;
        const Vec128 halves[] = {dest, load(16)};
        for (unsigned i = 0; i < 128 / width; ++i) {
            auto x = lane(halves[i / (64 / width)], i % (64 / width), width * 2);
            replace(dest, i, width, std::clamp(signed32(extend(x, width * 2)), low, high));
        }
        return true;
    }
    case 0x64: case 0x65: case 0x66: case 0x74: case 0x75: case 0x76: case 0xd4:
    case 0xf8: case 0xf9: case 0xfa: case 0xfb: case 0xfc: case 0xfd: case 0xfe: {
        if (!small) return false;
        unsigned width = op == 0xd4 ? 64 : 8u << (op & 3);
        Vec128 value = load(16);
        for (unsigned i = 0; i < 128 / width; ++i) {
            Word x = lane(dest, i, width), y = lane(value, i, width);
            Word result = op < 0x80 ? (x == y ? mask(width) : 0) : op >= 0xf8 && op <= 0xfb ? x - y : x + y;
            if (op < 0x70) result = int64_t(extend(x, width)) > int64_t(extend(y, width)) ? mask(width) : 0;
            replace(dest, i, width, result);
        }
        return true;
    }
    case 0xae: return a.direct && a.index == 0 && group >= 5;
    default: return false;
    }
}
}
