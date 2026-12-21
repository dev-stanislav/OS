/* fnmatch(): shell patterns.  Time is at most pattern * string: after a
 * mismatch only the last "*" is tried again, which is enough. */
#include "libc.h"
#include <fnmatch.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#define INVALID 0x40000000u             /* bytes that are not UTF-8 match themselves */

static uint32_t next_char(const char **s, const char *end)
{
    uint32_t c;
    int n = __utf8_decode(*s, (size_t)(end - *s), &c);
    if (n <= 0) return INVALID | (unsigned char)*(*s)++;
    *s += n;
    return c;
}
static uint32_t fold(uint32_t c) { return c & INVALID ? c : (uint32_t)towlower((wint_t)c); }

/* Matches c against the bracket expression at p (after the '[').  Returns 1 or
 * 0 and moves *p behind it, or -1 if there is no closing bracket. */
static int match_bracket(const char **p, const char *end, uint32_t c, int flags)
{
    const char *s = *p;
    int negate = s < end && (*s == '!' || *s == '^'), found = 0, first = 1;
    uint32_t low = fold(c), up = c & INVALID ? c : (uint32_t)towupper((wint_t)c);
    s += negate;
    for (;; first = 0) {
        if (s >= end) return -1;
        if (*s == ']' && !first) break;
        if (*s == '[' && s + 1 < end && s[1] == ':') {
            const char *stop = memchr(s + 2, ':', (size_t)(end - s - 2));
            char name[16];
            if (stop && stop + 1 < end && stop[1] == ']' && stop - s - 2 < (long)sizeof(name)) {
                memcpy(name, s + 2, (size_t)(stop - s - 2));
                name[stop - s - 2] = 0;
                wctype_t type = wctype(name);
                if (!(c & INVALID) && type
                    && (iswctype((wint_t)c, type)
                        || (flags & FNM_CASEFOLD && (iswctype((wint_t)low, type)
                                                     || iswctype((wint_t)up, type))))) found = 1;
                s = stop + 2;
                continue;
            }
        }
        if (*s == '\\' && !(flags & FNM_NOESCAPE) && s + 1 < end) s++;
        uint32_t from = next_char(&s, end), to = from;
        if (s + 1 < end && *s == '-' && s[1] != ']') {
            s++;
            if (*s == '\\' && !(flags & FNM_NOESCAPE) && s + 1 < end) s++;
            to = next_char(&s, end);
        }
        if (from <= c && c <= to) found = 1;
        if (flags & FNM_CASEFOLD && ((from <= low && low <= to) || (from <= up && up <= to))) found = 1;
    }
    *p = s + 1;
    return found != negate;
}

/* One path component, or everything without FNM_PATHNAME. */
static int match_part(const char *p, const char *p_end, const char *s, const char *s_end, int flags)
{
    const char *star = NULL, *again = NULL;
    if (flags & FNM_PERIOD && s < s_end && *s == '.') {
        if (p < p_end && *p == '\\' && !(flags & FNM_NOESCAPE)) {
            if (p + 1 >= p_end || p[1] != '.') return 0;
        } else if (p >= p_end || *p != '.') {
            return 0;
        }
    }
    for (;;) {
        if (p < p_end && *p == '*') {
            while (p < p_end && *p == '*') p++;
            if (p == p_end) return 1;
            star = p, again = s;
            continue;
        }
        if (s == s_end) return p == p_end;
        const char *t = s;
        uint32_t c = next_char(&t, s_end);
        int ok = 0;
        if (p < p_end) {
            const char *q = p;
            if (*p == '?') {
                q++;
                ok = 1;
            } else if (*p == '[' && (q++, ok = match_bracket(&q, p_end, c, flags)) >= 0) {
                /* done */
            } else {
                q = p;
                if (*q == '\\' && !(flags & FNM_NOESCAPE) && q + 1 < p_end) q++;
                uint32_t want = next_char(&q, p_end);
                ok = want == c || (flags & FNM_CASEFOLD && fold(want) == fold(c));
            }
            if (ok) {
                p = q, s = t;
                continue;
            }
        }
        if (!star) return 0;
        next_char(&again, s_end);
        p = star, s = again;
    }
}

/* Finds the '/' or the end after one component of the pattern (a '/' inside
 * brackets counts too: POSIX makes such a bracket an ordinary character).
 * *stop is where the text ends: for "\\/" that is before the backslash. */
static const char *component(const char *p, int flags, const char **stop)
{
    for (; *p && *p != '/'; p++)
        if (*p == '\\' && !(flags & FNM_NOESCAPE) && p[1]) {
            if (p[1] == '/') return *stop = p, p + 1;
            p++;
        }
    return *stop = p;
}

int fnmatch(const char *pattern, const char *string, int flags)
{
    const char *p = pattern, *s = string;
    if (!(flags & FNM_PATHNAME)) {
        const char *end = p + strlen(p), *s_end = s + strlen(s);
        if (match_part(p, end, s, s_end, flags)) return 0;
        if (flags & FNM_LEADING_DIR)
            for (const char *cut = strchr(s, '/'); cut; cut = strchr(cut + 1, '/'))
                if (match_part(p, end, s, cut, flags)) return 0;
        return FNM_NOMATCH;
    }
    for (;;) {
        const char *stop, *p_end = component(p, flags, &stop), *s_end = strchrnul(s, '/');
        if (!match_part(p, stop, s, s_end, flags)) return FNM_NOMATCH;
        if (!*p_end) return !*s_end || flags & FNM_LEADING_DIR ? 0 : FNM_NOMATCH;
        if (!*s_end) return FNM_NOMATCH;
        p = p_end + 1, s = s_end + 1;
    }
}
