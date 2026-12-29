#include "decoder.h"

namespace wincompat
{
bool Decoder::extended(unsigned op)
{
    if (op >= 0x40 && op <= 0x4f) {
        auto a = decode();
        Word x = get(a, bits);
        if (condition(op)) setReg(reg, bits, x);
        return true;
    }
    if (op >= 0x80 && op <= 0x8f) {
        unsigned w = small && !p.info.x64 ? 16 : 32;
        Word rel = extend(fetch(w / 8), w);
        if (condition(op)) c.ip = w == 16 ? (c.ip + rel) & 65535 : p.trim(c.ip + rel);
        return true;
    }
    if (op >= 0x90 && op <= 0x9f) {
        auto a = decode();
        put(a, 8, condition(op));
        return true;
    }
    if (op >= 0xc8 && op <= 0xcf) {
        Word x = readReg(index(op), bits), result = 0;
        for (unsigned i = 0; i < bits; i += 8) result = (result << 8) | ((x >> i) & 255);
        setReg(index(op), bits, result);
        return true;
    }
    switch (op) {
    case 0x18: case 0x1f: decode(); return true;
    case 0x1e: {
        unsigned end = byte();
        return rep == 0xf3 && (end == 0xfa || end == 0xfb);
    }
    case 0x31: {
        Word stamp = (p.ticks - p.start) * 1000000 + p.total;
        setReg(AX, 32, stamp);
        setReg(DX, 32, stamp >> 32);
        return true;
    }
    case 0xa2: {
        // Stable virtual CPU identification, independent of host features.
        unsigned leaf = uint32_t(c.r[AX]);
        c.r[AX] = c.r[BX] = c.r[CX] = c.r[DX] = 0;
        if (!leaf) {
            c.r[AX] = 1;
            c.r[BX] = 0x696e694d;
            c.r[DX] = 0x4d56534f;
            c.r[CX] = 0x20202020;
        } else if (leaf == 1) {
            c.r[AX] = 0x600;
            c.r[DX] = (1u << 15) | (1u << 26) | (1u << 25) | (1u << 4) | 1;
        } else if (leaf == 0x80000000) c.r[AX] = 0x80000001;
        else if (leaf == 0x80000001 && p.info.x64) c.r[DX] = 1u << 29;
        return true;
    }
    case 0xa3: case 0xab: case 0xb3: case 0xbb: case 0xba: {
        auto a = decode();
        unsigned which = op == 0xba ? group : (op >> 3) & 7;
        if (which < 4) return false;
        Word bit = op == 0xba ? byte() : readReg(reg, bits);
        if (!a.direct && op != 0xba) {
            Word offset = extend(bit & ~Word(bits - 1), bits);
            a.offset += (offset >> 3) | (offset & sign(64) ? Word(7) << 61 : 0);
        }
        Word value = get(a, bits), flag = Word(1) << (bit & (bits - 1));
        c.set(CF, value & flag);
        if (which == 5) put(a, bits, value | flag);
        if (which == 6) put(a, bits, value & ~flag);
        if (which == 7) put(a, bits, value ^ flag);
        return true;
    }
    case 0xa4: case 0xa5: case 0xac: case 0xad: {
        auto a = decode();
        unsigned k = ((op & 1) ? unsigned(c.r[CX]) : byte()) & (bits == 64 ? 63 : 31);
        if (!k) return true;
        if (k > bits) return false;
        Word x = get(a, bits), y = readReg(reg, bits), value;
        if (op & 8) {
            c.set(CF, (x >> (k - 1)) & 1);
            value = (x >> k) | (y << (bits - k));
        } else {
            c.set(CF, (x >> (bits - k)) & 1);
            value = (x << k) | (y >> (bits - k));
        }
        c.set(OF, (value ^ x) & sign(bits));
        common(value, bits);
        put(a, bits, value);
        return true;
    }
    case 0xaf: {
        auto a = decode();
        setReg(reg, bits, multiply(readReg(reg, bits), get(a, bits), bits, true, false));
        return true;
    }
    case 0xb0: case 0xb1: case 0xc0: case 0xc1: {
        auto a = decode();
        unsigned w = (op & 1) ? bits : 8;
        Word value = get(a, w), source = readReg(reg, w);
        if (op & 0x40) {
            put(a, w, alu(0, value, source, w));
            if (!a.direct || a.index != reg) setReg(reg, w, value);
        } else {
            alu(7, readReg(AX, w), value, w);
            if (c.test(ZF)) put(a, w, source);
            else setReg(AX, w, value);
        }
        return true;
    }
    case 0xb6: case 0xb7: case 0xbe: case 0xbf: {
        auto a = decode();
        unsigned w = (op & 1) ? 16 : 8;
        Word x = get(a, w);
        setReg(reg, bits, op & 8 ? extend(x, w) : x);
        return true;
    }
    case 0xb8: case 0xbc: case 0xbd: {
        auto a = decode();
        Word value = get(a, bits);
        unsigned count = 0;
        c.set(ZF, !value);
        if (op == 0xb8) {
            if (rep != 0xf3) return false;
            while (value) {
                ++count;
                value &= value - 1;
            }
            c.flags &= ~(OF | CF | SF | AF | PF);
        } else {
            if (rep != 0xf3 && !value) return true;
            while (count < bits && !(value & (op == 0xbc ? Word(1) << count : sign(bits) >> count))) ++count;
            if (rep == 0xf3) {
                c.set(CF, !value);
                c.set(ZF, count == 0);
            } else if (op == 0xbd) count = bits - count - 1;
        }
        setReg(reg, bits, count);
        return true;
    }
    default: return vectorOp(op);
    }
}
}
