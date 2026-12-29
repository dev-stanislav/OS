#include "decoder.h"

namespace wincompat
{
bool Decoder::run(unsigned op)
{
    const unsigned stack = small ? 2 : p.ptr();
    const unsigned w = op & 1 ? bits : 8;
    if (op < 0x40 && (op & 7) <= 5) {
        unsigned fn = op >> 3;
        if (op & 4) {
            Word b = imm(w);
            Word result = alu(fn, readReg(AX, w), b, w);
            if (fn != 7) setReg(AX, w, result);
        } else {
            auto a = decode(), b = target();
            if (op & 2) std::swap(a, b);
            Word result = alu(fn, get(a, w), get(b, w), w);
            if (fn != 7) put(a, w, result);
        }
        return true;
    }
    if (op >= 0x40 && op <= 0x4f) {
        bool carry = c.test(CF);
        setReg(index(op), bits, alu(op & 8 ? 5 : 0, readReg(index(op), bits), 1, bits));
        c.set(CF, carry);
        return true;
    }
    if (op >= 0x50 && op <= 0x5f) {
        if (op & 8) setReg(index(op), stack * 8, p.pop(stack));
        else p.push(c.r[index(op)], stack);
        return true;
    }
    if (op >= 0x70 && op <= 0x7f) {
        Word rel = extend(fetch(1), 8);
        if (condition(op)) c.ip = p.trim(c.ip + rel);
        return true;
    }
    if (op >= 0x90 && op <= 0x97) {
        unsigned other = index(op);
        if (other != AX) {
            Word temp = readReg(AX, bits);
            setReg(AX, bits, readReg(other, bits));
            setReg(other, bits, temp);
        }
        return true;
    }
    if (op >= 0xb0 && op <= 0xbf) {
        unsigned width = op < 0xb8 ? 8 : bits;
        setReg(index(op), width, fetch(width / 8));
        return true;
    }
    switch (op) {
    case 0x60: case 0x61: {
        if (p.info.x64) return false;
        Word initial = c.r[SP];
        for (unsigned i = 0; i < 8; ++i) {
            if (op == 0x60) p.push(i == SP ? initial : c.r[i], stack);
            else {
                Word value = p.pop(stack);
                if (7 - i != SP) setReg(7 - i, bits, value);
            }
        }
        return true;
    }
    case 0x63: {
        if (!p.info.x64) return false;
        auto a = decode();
        unsigned width = bits == 16 ? 16 : 32;
        setReg(reg, bits, extend(get(a, width), width));
        return true;
    }
    case 0x68: case 0x6a:
        p.push(op == 0x6a ? extend(fetch(1), 8) : imm(stack * 8), stack);
        return true;
    case 0x69: case 0x6b: {
        auto a = decode();
        Word value = op == 0x6b ? extend(fetch(1), 8) : imm(bits);
        setReg(reg, bits, multiply(get(a, bits), value, bits, true, false));
        return true;
    }
    case 0x80: case 0x81: case 0x83: {
        auto a = decode();
        Word value = op == 0x83 ? extend(fetch(1), 8) : imm(w);
        Word result = alu(group, get(a, w), value, w);
        if (group != 7) put(a, w, result);
        return true;
    }
    case 0x84: case 0x85: {
        auto a = decode();
        alu(4, get(a, w), readReg(reg, w), w);
        return true;
    }
    case 0x86: case 0x87: {
        auto a = decode();
        Word temp = get(a, w);
        put(a, w, readReg(reg, w));
        setReg(reg, w, temp);
        return true;
    }
    case 0x88: case 0x89: case 0x8a: case 0x8b: {
        auto a = decode();
        if (op & 2) setReg(reg, w, get(a, w));
        else put(a, w, readReg(reg, w));
        return true;
    }
    case 0x8d: {
        auto a = decode();
        if (a.direct) return false;
        setReg(reg, bits, addr(a, false));
        return true;
    }
    case 0x8f: {
        auto a = decode();
        if (group) return false;
        put(a, stack * 8, p.pop(stack));
        return true;
    }
    case 0x98: setReg(AX, bits, extend(c.r[AX], bits / 2)); return true;
    case 0x99: setReg(DX, bits, (c.r[AX] & sign(bits)) ? mask(bits) : 0); return true;
    case 0x9b: return true; // FWAIT, no asynchronous FPU operations
    case 0x9c: p.push(c.flags, stack); return true;
    case 0x9d: c.flags = (unsigned(p.pop(stack)) & 0xcd5) | 2; return true;
    case 0x9e: c.flags = (c.flags & ~0xd5) | ((unsigned(c.r[AX]) >> 8) & 0xd5); return true;
    case 0x9f: c.r[AX] = (c.r[AX] & ~Word(0xff00)) | ((c.flags & 255) << 8); return true;
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: {
        Operand a{false, 0, fetch(addressBits / 8)};
        if (op & 2) put(a, w, readReg(AX, w));
        else setReg(AX, w, get(a, w));
        return true;
    }
    case 0xa4: case 0xa5: case 0xa6: case 0xa7:
    case 0xaa: case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf:
        strings(op);
        return true;
    case 0xa8: case 0xa9: alu(4, readReg(AX, w), imm(w), w); return true;
    case 0xc0: case 0xc1: case 0xd0: case 0xd1: case 0xd2: case 0xd3: {
        auto a = decode();
        shift(a, w, op < 0xd0 ? byte() : op & 2 ? unsigned(c.r[CX] & 255) : 1);
        return true;
    }
    case 0xc2: case 0xc3: {
        Word cleanup = op == 0xc2 ? fetch(2) : 0;
        c.ip = p.pop(stack);
        c.r[SP] = p.trim(c.r[SP] + cleanup);
        return true;
    }
    case 0xc6: case 0xc7: {
        auto a = decode();
        if (group) return false;
        put(a, w, imm(w));
        return true;
    }
    case 0xc8: {
        Word alloc = fetch(2);
        if (byte()) return false;
        p.push(c.r[BP], stack);
        c.r[BP] = c.r[SP];
        c.r[SP] = p.trim(c.r[SP] - alloc);
        return true;
    }
    case 0xc9:
        c.r[SP] = c.r[BP];
        setReg(BP, stack * 8, p.pop(stack));
        return true;
    case 0xd8: case 0xd9: case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde: case 0xdf:
        return floating(op);
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: {
        Word rel = extend(fetch(1), 8);
        Word n = readReg(CX, addressBits);
        if (op != 0xe3) {
            n = (n - 1) & mask(addressBits);
            setReg(CX, addressBits, n);
        }
        if (op == 0xe3 ? !n : n && (op == 0xe2 || c.test(ZF) == (op == 0xe1))) c.ip = p.trim(c.ip + rel);
        return true;
    }
    case 0xe8: case 0xe9: case 0xeb: {
        unsigned width = op == 0xeb ? 8 : small && !p.info.x64 ? 16 : 32;
        Word rel = extend(fetch(width / 8), width);
        if (op == 0xe8) p.push(c.ip, stack);
        c.ip = p.trim(c.ip + rel);
        if (width == 16) c.ip &= 65535;
        return true;
    }
    case 0xf5: c.flags ^= CF; return true;
    case 0xf6: case 0xf7: {
        auto a = decode();
        if (group <= 1) {
            Word value = imm(w);
            alu(4, get(a, w), value, w);
        } else {
            Word value = get(a, w);
            if (group == 2) put(a, w, ~value);
            if (group == 3) put(a, w, alu(5, 0, value, w));
            if (group == 4 || group == 5) multiply(c.r[AX], value, w, group == 5, true);
            if (group >= 6) divide(value, w, group == 7);
        }
        return true;
    }
    case 0xf8: case 0xf9: c.set(CF, op & 1); return true;
    case 0xfc: case 0xfd: c.set(DF, op & 1); return true;
    case 0xfe: case 0xff: {
        auto a = decode();
        if (group <= 1) {
            bool carry = c.test(CF);
            put(a, w, alu(group ? 5 : 0, get(a, w), 1, w));
            c.set(CF, carry);
            return true;
        }
        if (op == 0xfe) return false;
        if (group == 2 || group == 4) {
            Word dest = get(a, p.info.x64 ? 64 : bits);
            if (group == 2) p.push(c.ip, p.info.x64 ? 8 : stack);
            c.ip = dest;
            return true;
        }
        if (group == 6) {
            p.push(get(a, stack * 8), stack);
            return true;
        }
        return false;
    }
    default: return false;
    }
}
}
