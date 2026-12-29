#include "engine.h"

namespace wincompat
{
// The compare procedure is application code. Resume this merge after
// each interpreted comparison, so it shares the normal instruction budget.
bool Process::sortCall()
{
    if (sorts.empty() || sorts.back().depth != callbacks.size()) {
        Word n = arg(1), size = arg(2);
        if (n < 2) return true;
        if (!size || n > 262144 || size > 8 * MiB / n || !arg(3) || sorts.size() >= 8)
            return fail("Invalid or oversized qsort request");
        if (!span(arg(0), n * size, Write)) return false;
        auto& s = sorts.emplace_back();
        s.gate = cpu.ip;
        s.base = arg(0);
        s.n = unsigned(n);
        s.size = unsigned(size);
        s.compare = arg(3);
        s.depth = callbacks.size();
        s.order.resize(s.n);
        s.merged.resize(s.n);
        for (unsigned i = 0; i < s.n; ++i) s.order[i] = i;
    }
    auto& s = sorts.back();
    if (s.waiting) {
        unsigned index = signed32(cpu.r[AX]) <= 0 ? s.i++ : s.j++;
        s.merged[s.pos++] = s.order[index];
        s.waiting = false;
    }
    while (s.width < s.n) {
        unsigned mid = std::min(s.start + s.width, s.n);
        unsigned end = std::min(s.start + 2 * s.width, s.n);
        if (s.pos == s.start) { s.i = s.start; s.j = mid; }
        if (s.i < mid && s.j < end) {
            s.waiting = true;
            callback(s.compare, {s.base + s.order[s.i] * s.size});
            secondParam = s.base + s.order[s.j] * s.size;
            return state != State::Error;
        }
        while (s.i < mid) s.merged[s.pos++] = s.order[s.i++];
        while (s.j < end) s.merged[s.pos++] = s.order[s.j++];
        s.start = end;
        if (end == s.n) {
            s.order.swap(s.merged);
            s.start = s.pos = 0;
            s.width *= 2;
        }
    }
    size_t bytes = size_t(s.n) * s.size;
    auto* data = span(s.base, bytes, Write);
    if (!data) return false;
    vector<Byte> merged(bytes);
    for (unsigned i = 0; i < s.n; ++i)
        memcpy(merged.data() + i * s.size, data + s.order[i] * s.size, s.size);
    memcpy(data, merged.data(), bytes);
    work += bytes;
    sorts.pop_back();
    return true;
}
}
