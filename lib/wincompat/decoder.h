#pragma once
#include "engine.h"

namespace wincompat
{
// Decode exactly one instruction per scheduling unit, including one element
// of a repeated string instruction. IP points past the operand at use time.
struct Decoder {
    Process& p;
    Cpu& c;
    Word start;
    unsigned size = 0, bits = 32, addressBits = 32;
    unsigned rex = 0, rep = 0, mod = 0, group = 0, reg = 0;
    bool small = false, thread = false;
    explicit Decoder(Process& process) : p(process), c(p.cpu), start(c.ip) {}

    struct Operand {
        bool direct;
        unsigned index;
        Word offset = 0;
        bool relative = false;
    };
    Word fetch(unsigned n);
    Word imm(unsigned width) { return width == 64 ? extend(fetch(4), 32) : fetch(width / 8); }
    unsigned byte() { return unsigned(fetch(1)); }
    unsigned index(unsigned op) const { return (op & 7) + (rex & 1) * 8; }
    Operand decode();
    Operand target() const { return {true, reg}; }
    Word addr(Operand operand, bool segment = true) const;
    Word get(Operand operand, unsigned w);
    void put(Operand operand, unsigned w, Word x);
    Word readReg(unsigned i, unsigned w);
    void setReg(unsigned i, unsigned w, Word x);
    void common(Word result, unsigned w);
    Word alu(unsigned op, Word a, Word b, unsigned w);
    bool condition(unsigned which) const;
    void shift(Operand operand, unsigned w, unsigned count);
    Word multiply(Word a, Word b, unsigned w, bool isSigned, bool full);
    void divide(Word divisor, unsigned w, bool isSigned);
    void strings(unsigned op);
    bool vectorOp(unsigned op);
    bool floating(unsigned op);
    bool extended(unsigned op);
    bool run(unsigned op);
    void execute();
};
}
