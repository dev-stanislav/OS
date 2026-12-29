#include "decoder.h"

namespace wincompat
{
Word Decoder::fetch(unsigned n)
{
    if (size + n > 15) {
        p.fail("x86 instruction exceeds 15 bytes");
        return 0;
    }
    Word value = p.read(c.ip, n, Process::Execute);
    c.ip = p.trim(c.ip + n);
    size += n;
    return value;
}

Decoder::Operand Decoder::decode()
{
    unsigned raw = byte();
    mod = raw >> 6;
    group = (raw >> 3) & 7;
    reg = group + (rex & 4) * 2;
    Operand o{mod == 3, index(raw)};
    if (o.direct) return o;
    unsigned base = raw & 7;
    if (addressBits == 16) {
        if (!mod && base == 6) o.offset = fetch(2);
        else {
            constexpr unsigned primary[] = {BX, BX, BP, BP, SI, DI, BP, BX};
            o.offset = c.r[primary[base]];
            if (base < 4) o.offset += c.r[(base & 1) ? DI : SI];
        }
        if (mod == 2) o.offset += fetch(2);
    } else {
        bool sib = base == 4;
        if (sib) {
            unsigned s = byte();
            unsigned ix = ((s >> 3) & 7) + (rex & 2) * 4;
            if (ix != SP) o.offset += c.r[ix] << (s >> 6);
            base = s & 7;
        }
        if (!mod && base == 5) {
            o.offset += extend(fetch(4), 32);
            o.relative = !sib && p.info.x64;
        } else o.offset += c.r[index(base)];
        if (mod == 2) o.offset += extend(fetch(4), 32);
    }
    if (mod == 1) o.offset += extend(fetch(1), 8);
    return o;
}

Word Decoder::addr(Operand o, bool segment) const
{
    Word offset = o.offset + (o.relative ? c.ip : 0);
    return p.trim((offset & mask(addressBits)) + (thread && segment ? p.environment.base : 0));
}

Word Decoder::readReg(unsigned i, unsigned w)
{
    if (w == 8 && !rex && i >= 4 && i <= 7) return (c.r[i - 4] >> 8) & 255;
    return c.r[i] & mask(w);
}

void Decoder::setReg(unsigned i, unsigned w, Word x)
{
    if (w == 8 && !rex && i >= 4 && i <= 7) c.r[i - 4] = (c.r[i - 4] & ~Word(0xff00)) | ((x & 255) << 8);
    else if (w < 32) c.r[i] = (c.r[i] & ~mask(w)) | (x & mask(w));
    else c.r[i] = x & mask(w);
}

Word Decoder::get(Operand o, unsigned w)
{
    return o.direct ? readReg(o.index, w) : p.read(addr(o), w / 8);
}

void Decoder::put(Operand o, unsigned w, Word x)
{
    if (o.direct) setReg(o.index, w, x);
    else p.write(addr(o), w / 8, x);
}

void Decoder::strings(unsigned op)
{
    const unsigned w = (op & 1) ? bits : 8;
    Word count = readReg(CX, addressBits);
    if (rep && !count) return;
    const Word change = c.test(DF) ? -Word(w / 8) : Word(w / 8);
    Word source = readReg(SI, addressBits), dest = readReg(DI, addressBits);
    Word value = readReg(AX, w);
    if (op <= 0xa7 || (op & ~1u) == 0xac) {
        value = p.read(p.trim(source + (thread ? p.environment.base : 0)), w / 8);
        setReg(SI, addressBits, source + change);
    }
    bool compare = (op & ~1u) == 0xa6 || (op & ~1u) == 0xae;
    if ((op & ~1u) == 0xac) setReg(AX, w, value);
    else {
        if (compare) alu(7, value, p.read(dest, w / 8), w);
        else p.write(dest, w / 8, value);
        setReg(DI, addressBits, dest + change);
    }
    if (rep) {
        setReg(CX, addressBits, --count);
        if (count && (!compare || c.test(ZF) == (rep == 0xf3))) c.ip = start;
    }
}

void Decoder::execute()
{
    unsigned op;
    bool addressOverride = false;
    while (true) {
        op = byte();
        if (p.state == State::Error) return;
        if (p.info.x64 && op >= 0x40 && op < 0x50) {
            rex = op;
            continue;
        }
        if (op == 0x66) small = true;
        else if (op == 0x67) addressOverride = true;
        else if (op == 0xf2 || op == 0xf3) rep = op;
        else if (op == 0x64 || op == 0x65) thread = op == (p.info.x64 ? 0x65u : 0x64u);
        else if (op == 0x2e || op == 0x36 || op == 0x3e || op == 0x26) thread = false;
        else if (op != 0xf0) break;
        rex = 0;
    }
    bits = (rex & 8) ? 64 : small ? 16 : 32;
    addressBits = p.ptr() * (addressOverride ? 4 : 8);
    bool two = op == 15;
    if (two) op = byte();
    if (!(two ? extended(op) : run(op))) {
        c.ip = start;
        p.fail("Unsupported instruction " + hex(two ? (0xf00 | op) : op));
    }
}

void Process::instruction()
{
    Decoder(*this).execute();
}
}
