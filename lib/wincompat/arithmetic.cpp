#include "decoder.h"

namespace wincompat
{
void Decoder::common(Word result, unsigned w)
{
    c.set(ZF, !(result & mask(w)));
    c.set(SF, result & sign(w));
    unsigned x = unsigned(result) & 255;
    c.set(PF, (0x9669u >> ((x ^ (x >> 4)) & 15)) & 1);
}

Word Decoder::alu(unsigned op, Word a, Word b, unsigned w)
{
    const Word m = mask(w);
    a &= m;
    b &= m;
    Word carry = (op == 2 || op == 3) && c.test(CF);
    Word result;
    if (op == 0 || op == 2) {
        result = (a + b + carry) & m;
        c.set(CF, result < a || (carry && result == a));
        c.set(OF, ~(a ^ b) & (a ^ result) & sign(w));
        c.set(AF, (a ^ b ^ result) & 16);
    } else if (op == 3 || op == 5 || op == 7) {
        result = (a - b - carry) & m;
        c.set(CF, a < b || (carry && a == b));
        c.set(OF, (a ^ b) & (a ^ result) & sign(w));
        c.set(AF, (a ^ b ^ result) & 16);
    } else {
        result = op == 1 ? a | b : op == 4 ? a & b : a ^ b;
        c.flags &= ~(CF | OF | AF);
    }
    common(result, w);
    return result;
}

bool Decoder::condition(unsigned which) const
{
    bool predicate = false;
    switch ((which >> 1) & 7) {
    case 0: predicate = c.test(OF); break;
    case 1: predicate = c.test(CF); break;
    case 2: predicate = c.test(ZF); break;
    case 3: predicate = c.test(CF | ZF); break;
    case 4: predicate = c.test(SF); break;
    case 5: predicate = c.test(PF); break;
    case 6: predicate = c.test(SF) != c.test(OF); break;
    case 7: predicate = c.test(ZF) || c.test(SF) != c.test(OF); break;
    }
    return predicate != bool(which & 1);
}

void Decoder::shift(Operand operand, unsigned w, unsigned count)
{
    count &= w == 64 ? 63 : 31;
    if (!count) return;
    Word a = get(operand, w), x = a;
    bool last = c.test(CF);
    const Word top = sign(w);
    // Use single-bit steps for through-carry rotates and narrow operands.
    // This also avoids any host shift by the width of the host word.
    for (unsigned i = 0; i < count; ++i) {
        bool bit = false;
        if (group == 1 || group == 3 || group == 5 || group == 7) {
            bit = x & 1;
            x >>= 1;
            if ((group == 1 && bit) || (group == 3 && last) || (group == 7 && (a & top))) x |= top;
        } else {
            bit = x & top;
            x = (x << 1) & mask(w);
            if ((group == 0 && bit) || (group == 2 && last)) ++x;
        }
        last = bit;
    }
    c.set(CF, last);
    if (count == 1) {
        if (group == 1 || group == 3) c.set(OF, (x ^ (x << 1)) & top);
        else if (group == 5) c.set(OF, a & top);
        else if (group == 7) c.set(OF, false);
        else c.set(OF, bool(x & top) != last);
    }
    if (group >= 4) common(x, w);
    put(operand, w, x);
}

Word Decoder::multiply(Word a, Word b, unsigned w, bool isSigned, bool full)
{
    a &= mask(w);
    b &= mask(w);
    const Word lo = (a * b) & mask(w);
    Word hi;
    if (w < 64) hi = (a * b) >> w;
    else {
        const Word xl = uint32_t(a), yl = uint32_t(b), xh = a >> 32, yh = b >> 32;
        const Word middle = (xl * yl >> 32) + uint32_t(xh * yl) + uint32_t(xl * yh);
        hi = xh * yh + (xh * yl >> 32) + (xl * yh >> 32) + (middle >> 32);
    }
    if (isSigned) {
        if (a & sign(w)) hi -= b;
        if (b & sign(w)) hi -= a;
        hi &= mask(w);
    }
    const bool overflow = hi != (isSigned && (lo & sign(w)) ? mask(w) : 0);
    c.set(CF, overflow);
    c.set(OF, overflow);
    if (full) {
        if (w == 8) setReg(AX, 16, lo | (hi << 8));
        else {
            setReg(AX, w, lo);
            setReg(DX, w, hi);
        }
    }
    return lo;
}

void Decoder::divide(Word divisor, unsigned w, bool isSigned)
{
    const Word m = mask(w);
    Word lo = c.r[AX] & m;
    Word hi = w == 8 ? ((c.r[AX] >> 8) & 255) : c.r[DX] & m;
    const bool negative = isSigned && (hi & sign(w));
    const bool divisorNegative = isSigned && (divisor & sign(w));
    if (negative) {
        lo = -lo & m;
        hi = (~hi + (lo == 0)) & m;
    }
    if (divisorNegative) divisor = -divisor & m;
    if (!divisor || hi >= divisor) {
        p.fail(divisor ? "Integer division overflow" : "Integer division by zero");
        return;
    }
    Word quotient = 0;
    for (unsigned i = w; i > 0; --i) {
        const bool carry = hi >> 63;
        hi = (hi << 1) | ((lo >> (i - 1)) & 1);
        if (carry || hi >= divisor) {
            hi -= divisor;
            quotient |= Word(1) << (i - 1);
        }
    }
    bool minus = negative != divisorNegative;
    if (isSigned && quotient > sign(w) - unsigned(!minus)) {
        p.fail("Signed division overflow");
        return;
    }
    if (minus) quotient = -quotient;
    if (negative) hi = -hi;
    if (w == 8) setReg(AX, 16, (quotient & 255) | (hi << 8));
    else {
        setReg(AX, w, quotient);
        setReg(DX, w, hi);
    }
}
}
