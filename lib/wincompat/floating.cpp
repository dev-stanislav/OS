#include "decoder.h"
#include <cmath>

namespace wincompat
{
// x87 values use double precision. Exception masks are private to the
// emulated application, never installed in the processor running MiniOS.
bool Decoder::floating(unsigned op)
{
    auto a = decode();
    unsigned i = a.index & 7;
    auto& top = c.fpTop;
    double& x = c.fp[top];
    double& y = c.fp[(top + i) & 7];
    auto push = [&](double v) { top = (top + 7) & 7; c.fp[top] = v; };
    auto pop = [&]() { top = (top + 1) & 7; };
    auto compare = [&](double v, bool integer) {
        bool nan = std::isnan(x) || std::isnan(v);
        if (integer) {
            c.set(CF, nan || x < v);
            c.set(ZF, nan || x == v);
            c.set(PF, nan);
            c.flags &= ~(AF | OF | SF);
        } else {
            c.fpFlags = nan ? 0x4500 : x < v ? 0x100 : x == v ? 0x4000 : 0;
        }
    };
    auto rounded = [&](double v) {
        unsigned mode = (c.fpControl >> 10) & 3;
        return mode == 0 ? std::nearbyint(v) : mode == 1 ? std::floor(v) : mode == 2 ? std::ceil(v) : std::trunc(v);
    };
    auto load = [&](unsigned n, bool integer) -> double {
        Word value = p.read(addr(a), n);
        if (integer) return double(int64_t(extend(value, n * 8)));
        if (n == 4) {
            float single;
            memcpy(&single, &value, 4);
            return single;
        }
        double real;
        memcpy(&real, &value, 8);
        return real;
    };
    if (a.direct) {
        if (op == 0xdf && group == 4 && !i) {
            setReg(AX, 16, c.fpFlags | (top << 11));
            return true;
        }
        if (op == 0xdb && group == 4 && (i == 2 || i == 3)) {
            c.fpFlags = 0;
            if (i == 3) { top = 0; c.fpControl = 0x37f; }
            return true;
        }
        if ((op == 0xdb || op == 0xdf) && (group == 5 || group == 6)) {
            compare(y, true);
            if (op == 0xdf) pop();
            return true;
        }
        if (op == 0xd9) {
            if (group == 0) push(y);
            else if (group == 1) std::swap(x, y);
            else if (group == 2 && !i) return true;
            else if (group == 4 && !i) x = -x;
            else if (group == 4 && i == 1) x = std::fabs(x);
            else if (group == 4 && i == 4) compare(0, false);
            else if (group == 5 && i <= 6) {
                constexpr double constants[] = {1, 3.321928094887362, 1.442695040888963, 3.141592653589793,
                                                0.3010299956639812, 0.6931471805599453, 0};
                push(constants[i]);
            } else if (group == 7 && i == 2) x = std::sqrt(x);
            else if (group == 7 && i == 4) x = rounded(x);
            else if (group == 7 && i == 6) x = std::sin(x);
            else if (group == 7 && i == 7) x = std::cos(x);
            else return false;
            return true;
        }
        if (op == 0xdd) {
            if (group == 2 || group == 3) y = x;
            else if (group == 4 || group == 5) compare(y, false);
            else return false;
            if (group & 1) pop();
            return true;
        }
        if (op == 0xda && group == 5 && i == 1) {
            compare(y, false);
            pop();
            pop();
            return true;
        }
        if (op != 0xd8 && op != 0xdc && op != 0xde) return false;
    } else if (op & 1) {
        if (op == 0xd9 && group == 5) {
            c.fpControl = unsigned(get(a, 16));
            return true;
        }
        if (op == 0xd9 && group == 7) { put(a, 16, c.fpControl); return true; }
        if (op == 0xdd && group == 7) { put(a, 16, c.fpFlags | (top << 11)); return true; }
        const bool integer = op == 0xdb || op == 0xdf;
        const unsigned n = op == 0xdf ? (group >= 5 ? 8 : 2) : op == 0xdd ? 8 : 4;
        if (!group || (op == 0xdf && group == 5)) push(load(n, integer));
        else if (group == 1 || group == 2 || group == 3 || (op == 0xdf && group == 7)) {
            Word value = 0;
            if (integer || group == 1) {
                double v = group == 1 ? std::trunc(x) : rounded(x);
                Word limit = sign(n * 8);
                value = v >= -double(limit) && v < double(limit) ? Word(int64_t(v)) : limit;
            } else if (n == 4) {
                float single = float(x);
                memcpy(&value, &single, 4);
            } else memcpy(&value, &x, 8);
            p.write(addr(a), n, value);
            if (group & 1) pop();
        } else return false;
        return true;
    }
    double v = a.direct ? y : load(op == 0xde ? 2 : op == 0xdc ? 8 : 4, op == 0xda || op == 0xde);
    if (group == 2 || group == 3) {
        compare(v, false);
        if (group == 3) pop();
    } else {
        double& target = a.direct && op != 0xd8 ? y : x;
        if (!group) target = x + v;
        if (group == 1) target = x * v;
        if (group == 4) target = x - v;
        if (group == 5) target = v - x;
        if (group == 6) target = x / v;
        if (group == 7) target = v / x;
    }
    if (a.direct && op == 0xde) pop();
    return true;
}
}
