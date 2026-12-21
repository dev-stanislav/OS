// The parts of std::string that are not worth inlining.
#include <errno.h>
#include <limits.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>

namespace std {

void string::grow(size_t want)
{
    if (want > max_size()) __cxx_fatal("string too long");
    size_t cap = capacity() * 2;
    if (cap < want) cap = want;
    cap |= 15;                          // a multiple of 16 together with the 0
    char *q = static_cast<char *>(::operator new(cap + 1));
    memcpy(q, p, n + 1);
    if (!is_local()) ::operator delete(p);
    p = q;
    room = cap;
}
char *string::open(size_t pos, size_t remove, size_t add)
{
    check(pos);
    if (remove > n - pos) remove = n - pos;
    if (add > remove) {
        if (add - remove > max_size() - n) __cxx_fatal("string too long");
        if (n + (add - remove) > capacity()) grow(n + (add - remove));
    }
    if (add != remove) {
        memmove(p + pos + add, p + pos + remove, n - pos - remove);
        n = n - remove + add;
        p[n] = 0;
    }
    return p + pos;
}
string &string::replace(size_t pos, size_t count, const char *s, size_t len)
{
    if (len && s >= p && s <= p + n) {
        // A part of this string.  At the end it stays valid if nothing moves.
        if (pos != n || count || len > capacity() - n) return replace(pos, count, string(s, len));
        memmove(p + n, s, len);
        n += len;
        p[n] = 0;
        return *this;
    }
    char *gap = open(pos, count, len);
    if (len) memcpy(gap, s, len);
    return *this;
}
string __cxx::join(string_view a, string_view b)
{
    string s;
    s.reserve(a.size() + b.size());
    s.append(a.data(), a.size());
    s.append(b.data(), b.size());
    return s;
}

static string from_integer(unsigned long long v, bool negative)
{
    char buf[24], *p = buf + sizeof(buf);
    do *--p = char('0' + v % 10); while (v /= 10);
    if (negative) *--p = '-';
    return string(p, size_t(buf + sizeof(buf) - p));
}
string to_string(long long v) { return from_integer(v < 0 ? 0 - (unsigned long long)v : (unsigned long long)v, v < 0); }
string to_string(unsigned long long v) { return from_integer(v, false); }
string to_string(int v) { return to_string((long long)v); }
string to_string(long v) { return to_string((long long)v); }
string to_string(unsigned v) { return from_integer(v, false); }
string to_string(unsigned long v) { return from_integer(v, false); }
string to_string(double v)
{
    char buf[400];
    int n = snprintf(buf, sizeof(buf), "%f", v);        // at most 317 characters
    return string(buf, size_t(n));
}
string to_string(long double v)
{
    int n = snprintf(nullptr, 0, "%Lf", v);
    string s(size_t(n), 0);
    snprintf(s.data(), size_t(n) + 1, "%Lf", v);
    return s;
}

template <class T, class F> static T parse(const string &s, size_t *pos, F convert)
{
    char *end;
    int saved = errno;
    errno = 0;
    T v = convert(s.c_str(), &end);
    if (end == s.c_str()) __cxx_fatal("std::sto*: not a number");
    if (errno == ERANGE) __cxx_fatal("std::sto*: out of range");
    errno = saved;
    if (pos) *pos = size_t(end - s.c_str());
    return v;
}
long long stoll(const string &s, size_t *pos, int base)
{ return parse<long long>(s, pos, [&](const char *p, char **end) { return strtoll(p, end, base); }); }
unsigned long long stoull(const string &s, size_t *pos, int base)
{ return parse<unsigned long long>(s, pos, [&](const char *p, char **end) { return strtoull(p, end, base); }); }
long stol(const string &s, size_t *pos, int base)
{ return parse<long>(s, pos, [&](const char *p, char **end) { return strtol(p, end, base); }); }
unsigned long stoul(const string &s, size_t *pos, int base)
{ return parse<unsigned long>(s, pos, [&](const char *p, char **end) { return strtoul(p, end, base); }); }
int stoi(const string &s, size_t *pos, int base)
{
    long v = stol(s, pos, base);
    if (v < INT_MIN || v > INT_MAX) __cxx_fatal("std::sto*: out of range");
    return int(v);
}
float stof(const string &s, size_t *pos) { return parse<float>(s, pos, strtof); }
double stod(const string &s, size_t *pos) { return parse<double>(s, pos, strtod); }

} // namespace std
