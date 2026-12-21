/* The printf family. */
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "stdio_impl.h"

/* Where the text goes: a stream, or a string of limited size. */
struct out {
    FILE *f;
    char *s;
    size_t room;
};
enum { ALT = 1, ZERO = 2, LEFT = 4, SPACE = 8, PLUS = 16 };

static void put(struct out *o, const char *s, size_t n)
{
    if (o->f) {
        if (!(o->f->flags & F_ERR)) __stdio_write(o->f, s, n);
        return;
    }
    if (n > o->room) n = o->room;
    memcpy(o->s, s, n);
    o->s += n;
    o->room -= n;
}
/* Writes the padding of a field unless LEFT or ZERO is set.  Callers print it
 * three times with one of the bits flipped: blanks, zeros, trailing blanks. */
static void pad(struct out *o, char c, int width, int len, int flags)
{
    char block[64];
    if (flags & (LEFT | ZERO) || len >= width) return;
    size_t n = (size_t)(width - len);
    memset(block, c, n < sizeof(block) ? n : sizeof(block));
    for (; n > sizeof(block); n -= sizeof(block)) put(o, block, sizeof(block));
    put(o, block, n);
}

static char *decimal(uintmax_t v, char *end)
{
    for (; v > UINT32_MAX; v /= 10) *--end = (char)('0' + v % 10);
    for (uint32_t w = (uint32_t)v; w; w /= 10) *--end = (char)('0' + w % 10);
    return end;
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wparentheses"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wshift-op-parentheses"
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
static const char xdigits[] = "0123456789ABCDEF";
/* Correctly rounded output of floating point numbers by exact base 10^9
 * arithmetic.  From musl 1.2.4 (src/stdio/vfprintf.c), Copyright (c) 2005-2020
 * Rich Felker, et al., MIT licence (see lib/c/math/COPYRIGHT.musl). */
static int fmt_fp(struct out *f, long double y, int w, int p, int fl, int t)
{
	uint32_t big[(LDBL_MANT_DIG+28)/29 + 1          // mantissa expansion
		+ (LDBL_MAX_EXP+LDBL_MANT_DIG+28+8)/9]; // exponent expansion
	uint32_t *a, *d, *r, *z;
	int e2=0, e, i, j, l;
	char buf[9+LDBL_MANT_DIG/4], *s;
	const char *prefix="-0X+0X 0X-0x+0x 0x";
	int pl;
	char ebuf0[3*sizeof(int)], *ebuf=&ebuf0[3*sizeof(int)], *estr;

	pl=1;
	if (signbit(y)) {
		y=-y;
	} else if (fl & PLUS) {
		prefix+=3;
	} else if (fl & SPACE) {
		prefix+=6;
	} else prefix++, pl=0;

	if (!isfinite(y)) {
		char *s = (t&32)?"inf":"INF";
		if (y!=y) s=(t&32)?"nan":"NAN";
		pad(f, ' ', w, 3+pl, fl&~ZERO);
		put(f, prefix, pl);
		put(f, s, 3);
		pad(f, ' ', w, 3+pl, fl^LEFT);
		return MAX(w, 3+pl);
	}

	y = frexpl(y, &e2) * 2;
	if (y) e2--;

	if ((t|32)=='a') {
		long double round = 8.0;
		int re;

		if (t&32) prefix += 9;
		pl += 2;

		if (p<0 || p>=LDBL_MANT_DIG/4-1) re=0;
		else re=LDBL_MANT_DIG/4-1-p;

		if (re) {
			round *= 1<<(LDBL_MANT_DIG%4);
			while (re--) round*=16;
			if (*prefix=='-') {
				y=-y;
				y-=round;
				y+=round;
				y=-y;
			} else {
				y+=round;
				y-=round;
			}
		}

		estr=decimal(e2<0 ? -e2 : e2, ebuf);
		if (estr==ebuf) *--estr='0';
		*--estr = (e2<0 ? '-' : '+');
		*--estr = t+('p'-'a');

		s=buf;
		do {
			int x=y;
			*s++=xdigits[x]|(t&32);
			y=16*(y-x);
			if (s-buf==1 && (y||p>0||(fl&ALT))) *s++='.';
		} while (y);

		if (p > INT_MAX-2-(ebuf-estr)-pl)
			return -1;
		if (p && s-buf-2 < p)
			l = (p+2) + (ebuf-estr);
		else
			l = (s-buf) + (ebuf-estr);

		pad(f, ' ', w, pl+l, fl);
		put(f, prefix, pl);
		pad(f, '0', w, pl+l, fl^ZERO);
		put(f, buf, s-buf);
		pad(f, '0', l-(ebuf-estr)-(s-buf), 0, 0);
		put(f, estr, ebuf-estr);
		pad(f, ' ', w, pl+l, fl^LEFT);
		return MAX(w, pl+l);
	}
	if (p<0) p=6;

	if (y) y *= 0x1p28, e2-=28;

	if (e2<0) a=r=z=big;
	else a=r=z=big+sizeof(big)/sizeof(*big) - LDBL_MANT_DIG - 1;

	do {
		*z = y;
		y = 1000000000*(y-*z++);
	} while (y);

	while (e2>0) {
		uint32_t carry=0;
		int sh=MIN(29,e2);
		for (d=z-1; d>=a; d--) {
			uint64_t x = ((uint64_t)*d<<sh)+carry;
			*d = x % 1000000000;
			carry = x / 1000000000;
		}
		if (carry) *--a = carry;
		while (z>a && !z[-1]) z--;
		e2-=sh;
	}
	while (e2<0) {
		uint32_t carry=0, *b;
		int sh=MIN(9,-e2), need=1+(p+LDBL_MANT_DIG/3U+8)/9;
		for (d=a; d<z; d++) {
			uint32_t rm = *d & (1<<sh)-1;
			*d = (*d>>sh) + carry;
			carry = (1000000000>>sh) * rm;
		}
		if (!*a) a++;
		if (carry) *z++ = carry;
		/* Avoid (slow!) computation past requested precision */
		b = (t|32)=='f' ? r : a;
		if (z-b > need) z = b+need;
		e2+=sh;
	}

	if (a<z) for (i=10, e=9*(r-a); *a>=i; i*=10, e++);
	else e=0;

	/* Perform rounding: j is precision after the radix (possibly neg) */
	j = p - ((t|32)!='f')*e - ((t|32)=='g' && p);
	if (j < 9*(z-r-1)) {
		uint32_t x;
		/* We avoid C's broken division of negative numbers */
		d = r + 1 + ((j+9*LDBL_MAX_EXP)/9 - LDBL_MAX_EXP);
		j += 9*LDBL_MAX_EXP;
		j %= 9;
		for (i=10, j++; j<9; i*=10, j++);
		x = *d % i;
		/* Are there any significant digits past j? */
		if (x || d+1!=z) {
			long double round = 2/LDBL_EPSILON;
			long double small;
			if ((*d/i & 1) || (i==1000000000 && d>a && (d[-1]&1)))
				round += 2;
			if (x<i/2) small=0x0.8p0;
			else if (x==i/2 && d+1==z) small=0x1.0p0;
			else small=0x1.8p0;
			if (pl && *prefix=='-') round*=-1, small*=-1;
			*d -= x;
			/* Decide whether to round by probing round+small */
			if (round+small != round) {
				*d = *d + i;
				while (*d > 999999999) {
					*d--=0;
					if (d<a) *--a=0;
					(*d)++;
				}
				for (i=10, e=9*(r-a); *a>=i; i*=10, e++);
			}
		}
		if (z>d+1) z=d+1;
	}
	for (; z>a && !z[-1]; z--);
	
	if ((t|32)=='g') {
		if (!p) p++;
		if (p>e && e>=-4) {
			t--;
			p-=e+1;
		} else {
			t-=2;
			p--;
		}
		if (!(fl&ALT)) {
			/* Count trailing zeros in last place */
			if (z>a && z[-1]) for (i=10, j=0; z[-1]%i==0; i*=10, j++);
			else j=9;
			if ((t|32)=='f')
				p = MIN(p,MAX(0,9*(z-r-1)-j));
			else
				p = MIN(p,MAX(0,9*(z-r-1)+e-j));
		}
	}
	if (p > INT_MAX-1-(p || (fl&ALT)))
		return -1;
	l = 1 + p + (p || (fl&ALT));
	if ((t|32)=='f') {
		if (e > INT_MAX-l) return -1;
		if (e>0) l+=e;
	} else {
		estr=decimal(e<0 ? -e : e, ebuf);
		while(ebuf-estr<2) *--estr='0';
		*--estr = (e<0 ? '-' : '+');
		*--estr = t;
		if (ebuf-estr > INT_MAX-l) return -1;
		l += ebuf-estr;
	}

	if (l > INT_MAX-pl) return -1;
	pad(f, ' ', w, pl+l, fl);
	put(f, prefix, pl);
	pad(f, '0', w, pl+l, fl^ZERO);

	if ((t|32)=='f') {
		if (a>r) a=r;
		for (d=a; d<=r; d++) {
			char *s = decimal(*d, buf+9);
			if (d!=a) while (s>buf) *--s='0';
			else if (s==buf+9) *--s='0';
			put(f, s, buf+9-s);
		}
		if (p || (fl&ALT)) put(f, ".", 1);
		for (; d<z && p>0; d++, p-=9) {
			char *s = decimal(*d, buf+9);
			while (s>buf) *--s='0';
			put(f, s, MIN(9,p));
		}
		pad(f, '0', p+9, 9, 0);
	} else {
		if (z<=a) z=a+1;
		for (d=a; d<z && p>=0; d++) {
			char *s = decimal(*d, buf+9);
			if (s==buf+9) *--s='0';
			if (d!=a) while (s>buf) *--s='0';
			else {
				put(f, s++, 1);
				if (p>0||(fl&ALT)) put(f, ".", 1);
			}
			put(f, s, MIN(buf+9-s, p));
			p -= buf+9-s;
		}
		pad(f, '0', p+18, 18, 0);
		put(f, estr, ebuf-estr);
	}

	pad(f, ' ', w, pl+l, fl^LEFT);

	return MAX(w, pl+l);
}
#pragma clang diagnostic pop

/* --- Arguments ----------------------------------------------------------- */
enum { INT, LONG, LLONG, SIZE, PTR, DOUBLE, LDOUBLE, NONE };
union arg {
    intmax_t i;
    void *p;
    long double f;
};
static union arg fetch(int type, va_list *ap)
{
    union arg a = { 0 };
    switch (type) {
    case INT: a.i = va_arg(*ap, int); break;
    case LONG: a.i = va_arg(*ap, long); break;
    case LLONG: a.i = va_arg(*ap, long long); break;
    case SIZE: a.i = va_arg(*ap, ssize_t); break;
    case PTR: a.p = va_arg(*ap, void *); break;
    case DOUBLE: a.f = va_arg(*ap, double); break;
    case LDOUBLE: a.f = va_arg(*ap, long double); break;
    }
    return a;
}

struct spec {
    int flags, width, prec;             /* prec -1 = none */
    int width_arg, prec_arg, arg;       /* 0 = none, -1 = next, n = "n$" */
    int type, length;                   /* length: -2 hh, -1 h, 0, 1 l ... */
    char conv;
};
#define MAX_ARGS 32

/* Reads digits; -1 if there are none, -2 on overflow. */
static int number(const char **s)
{
    if ((unsigned)**s - '0' > 9) return -1;
    int n = 0;
    for (; (unsigned)**s - '0' <= 9; ++*s) {
        if (n > (INT_MAX - 9) / 10) n = -2;
        if (n >= 0) n = 10 * n + (**s - '0');
    }
    return n;
}
/* After '*': "n$" or nothing. */
static int star(const char **s)
{
    const char *p = *s;
    int n = number(&p);
    if (n < 0 || *p != '$') return -1;
    *s = p + 1;
    return n;
}

/* Parses what follows '%'.  Returns 0 if it makes no sense. */
static int parse(const char **fmt, struct spec *sp)
{
    const char *s = *fmt, *p = s;
    *sp = (struct spec){ .prec = -1, .arg = -1 };
    int n = number(&p);
    if (n > 0 && *p == '$') sp->arg = n, s = p + 1;
    for (;; s++) {
        if (*s == '#') sp->flags |= ALT;
        else if (*s == '0') sp->flags |= ZERO;
        else if (*s == '-') sp->flags |= LEFT;
        else if (*s == ' ') sp->flags |= SPACE;
        else if (*s == '+') sp->flags |= PLUS;
        else if (*s != '\'') break;     /* no digit grouping in the C locale */
    }
    if (*s == '*') s++, sp->width_arg = star(&s);
    else if ((n = number(&s)) != -1) sp->width = n;
    if (*s == '.') {
        s++;
        if (*s == '*') s++, sp->prec_arg = star(&s);
        else sp->prec = (n = number(&s)) == -1 ? 0 : n;
    }
    if (sp->width == -2 || sp->prec == -2) {
        errno = EOVERFLOW;
        return 0;
    }
    int type = INT;
    switch (*s) {
    case 'h': s++, sp->length = -1; if (*s == 'h') s++, sp->length = -2; break;
    case 'l': s++, sp->length = 1, type = LONG; if (*s == 'l') s++, type = LLONG; break;
    case 'q': case 'j': s++, sp->length = 2, type = LLONG; break;
    case 'z': case 't': s++, sp->length = 2, type = SIZE; break;
    case 'L': s++, sp->length = 3, type = LLONG; break;
    }
    sp->conv = *s++;
    switch (sp->conv) {
    case 'd': case 'i': case 'u': case 'o': case 'x': case 'X':
        break;
    case 'a': case 'A': case 'e': case 'E': case 'f': case 'F': case 'g': case 'G':
        type = sp->length == 3 ? LDOUBLE : DOUBLE;
        break;
    case 'C': sp->length = 1; sp->conv = 'c'; __attribute__((__fallthrough__));
    case 'c': type = INT; break;
    case 'S': sp->length = 1; sp->conv = 's'; __attribute__((__fallthrough__));
    case 's': case 'p': type = PTR; break;
    case 'm': case '%': type = NONE; break;
    default:                            /* includes %n, a security hole */
        errno = EINVAL;
        return 0;
    }
    sp->type = type;
    *fmt = s;
    return 1;
}

/* Collects positional arguments; their types decide how to walk the list. */
static int collect(const char *fmt, va_list *ap, union arg *args)
{
    unsigned char types[MAX_ARGS + 1];
    int max = 0;
    memset(types, NONE, sizeof(types));
    while (*(fmt = strchrnul(fmt, '%'))) {
        struct spec sp;
        fmt++;
        if (!parse(&fmt, &sp)) return -1;
        int uses[3][2] = { { sp.width_arg, INT }, { sp.prec_arg, INT }, { sp.arg, sp.type } };
        for (int i = 0; i < 3; i++) {
            int n = uses[i][0];
            if (!n || uses[i][1] == NONE) continue;
            if (n < 0 || n > MAX_ARGS) {        /* mixed styles, or too many */
                errno = EINVAL;
                return -1;
            }
            types[n] = (unsigned char)uses[i][1];
            if (n > max) max = n;
        }
    }
    for (int i = 1; i <= max; i++) {
        if (types[i] == NONE) {
            errno = EINVAL;
            return -1;
        }
        args[i] = fetch(types[i], ap);
    }
    return 0;
}

/* --- Conversions --------------------------------------------------------- */
static int put_field(struct out *o, const struct spec *sp, const char *prefix, int plen,
                     const char *body, int blen, int zeros)
{
    int len;
    if (__builtin_add_overflow(plen + blen, zeros, &len)) return -1;
    pad(o, ' ', sp->width, len, sp->flags);
    put(o, prefix, (size_t)plen);
    pad(o, '0', sp->width, len, sp->flags ^ ZERO);
    pad(o, '0', zeros, 0, 0);
    put(o, body, (size_t)blen);
    pad(o, ' ', sp->width, len, sp->flags ^ LEFT);
    return MAX(len, sp->width);
}

static int put_integer(struct out *o, struct spec *sp, intmax_t raw)
{
    char buf[3 * sizeof(uintmax_t)], *end = buf + sizeof(buf), *s = end;
    const char *prefix = "";
    int plen = 0;
    uintmax_t v = (uintmax_t)raw;
    int given = sp->prec >= 0;
    if (given) sp->flags &= ~ZERO;
    if (sp->conv == 'd' || sp->conv == 'i') {
        intmax_t i = sp->length == -2 ? (signed char)raw : sp->length == -1 ? (short)raw : raw;
        v = i < 0 ? 0 - (uintmax_t)i : (uintmax_t)i;
        prefix = i < 0 ? "-" : sp->flags & PLUS ? "+" : sp->flags & SPACE ? " " : "";
        plen = !!*prefix;
        s = decimal(v, s);
    } else {
        /* The argument was fetched as a signed type. */
        if (sp->length == -2) v = (unsigned char)raw;
        else if (sp->length == -1) v = (unsigned short)raw;
        else if (sp->type == INT) v = (unsigned)raw;
        else if (sp->type == LONG) v = (unsigned long)raw;
        else if (sp->type == SIZE) v = (size_t)raw;
        if (sp->conv == 'u') {
            s = decimal(v, s);
        } else if (sp->conv == 'o') {
            for (uintmax_t w = v; w; w >>= 3) *--s = (char)('0' + (w & 7));
            if ((sp->flags & ALT) && sp->prec < end - s + 1) sp->prec = (int)(end - s) + 1;
        } else {
            char lower = sp->conv == 'x' ? 32 : 0;
            for (uintmax_t w = v; w; w >>= 4) *--s = (char)(xdigits[w & 15] | lower);
            if (v && (sp->flags & ALT)) prefix = lower ? "0x" : "0X", plen = 2;
        }
    }
    if (!given) sp->prec = sp->prec > 1 ? sp->prec : 1;                  /* zero prints one digit */
    int len = (int)(end - s);
    return put_field(o, sp, prefix, plen, s, len, sp->prec > len ? sp->prec - len : 0);
}

static int put_wide(struct out *o, struct spec *sp, const wchar_t *ws)
{
    char buf[4];
    size_t bytes = 0;
    int n;
    for (const wchar_t *w = ws; *w; w++) {
        if (!(n = __utf8_encode(buf, (uint32_t)*w))) {
            errno = EILSEQ;
            return -1;
        }
        if (sp->prec >= 0 && bytes + (size_t)n > (size_t)sp->prec) break;
        if ((bytes += (size_t)n) > INT_MAX) return -1;
    }
    pad(o, ' ', sp->width, (int)bytes, sp->flags);
    for (size_t done = 0; done < bytes; done += (size_t)n) {
        n = __utf8_encode(buf, (uint32_t)*ws++);
        put(o, buf, (size_t)n);
    }
    pad(o, ' ', sp->width, (int)bytes, sp->flags ^ LEFT);
    return MAX((int)bytes, sp->width);
}

static int put_spec(struct out *o, struct spec *sp, union arg a, int saved_errno)
{
    char c;
    const char *s;
    size_t n;
    if (sp->flags & LEFT) sp->flags &= ~ZERO;
    switch (sp->conv) {
    case '%':
        put(o, "%", 1);
        return 1;
    case 'c':
        sp->flags &= ~ZERO;
        if (sp->length == 1) {
            char wide[4];
            int w = __utf8_encode(wide, (uint32_t)a.i);
            if (w) return put_field(o, sp, "", 0, wide, w, 0);
            errno = EILSEQ;
            return -1;
        }
        c = (char)a.i;
        return put_field(o, sp, "", 0, &c, 1, 0);
    case 'm':
    case 's':
        sp->flags &= ~ZERO;
        if (sp->conv == 's' && sp->length == 1 && a.p) return put_wide(o, sp, a.p);
        s = sp->conv == 'm' ? strerror(saved_errno) : a.p ? a.p : "(null)";
        n = sp->prec >= 0 ? strnlen(s, (size_t)sp->prec) : strlen(s);
        if (n > INT_MAX) return -1;
        return put_field(o, sp, "", 0, s, (int)n, 0);
    case 'p':
        if (!a.p) {
            sp->flags &= ~ZERO;
            return put_field(o, sp, "", 0, "(nil)", 5, 0);
        }
        a.i = (intmax_t)(uintptr_t)a.p;
        sp->conv = 'x';
        sp->type = LLONG;
        sp->flags |= ALT;
        break;
    case 'd': case 'i': case 'u': case 'o': case 'x': case 'X':
        break;
    default:
        return fmt_fp(o, a.f, sp->width, sp->prec, sp->flags, sp->conv);
    }
    return put_integer(o, sp, a.i);
}

static int format(struct out *o, const char *fmt, va_list *ap)
{
    union arg args[MAX_ARGS + 1];
    int total = 0, positional = -1, saved_errno = errno;
    const char *start = fmt;
    while (*fmt) {
        const char *next = strchrnul(fmt, '%');
        int n;
        if (next != fmt) {
            if (next - fmt > INT_MAX) goto overflow;
            put(o, fmt, (size_t)(next - fmt));
            if (__builtin_add_overflow(total, (int)(next - fmt), &total)) goto overflow;
            fmt = next;
            continue;
        }
        struct spec sp;
        fmt++;
        if (!parse(&fmt, &sp)) return -1;
        if (positional < 0 && sp.type != NONE) {
            positional = sp.arg > 0;
            if (positional && collect(start, ap, args) < 0) return -1;
        }
        if (positional <= 0 && (sp.arg > 0 || sp.width_arg > 0 || sp.prec_arg > 0)) {
            errno = EINVAL;
            return -1;
        }
        if (sp.width_arg) {
            sp.width = (int)(sp.width_arg > 0 ? args[sp.width_arg] : fetch(INT, ap)).i;
            if (sp.width < 0) {
                if (sp.width == INT_MIN) goto overflow;
                sp.flags |= LEFT;
                sp.width = -sp.width;
            }
        }
        if (sp.prec_arg) {
            sp.prec = (int)(sp.prec_arg > 0 ? args[sp.prec_arg] : fetch(INT, ap)).i;
            if (sp.prec < 0) sp.prec = -1;
        }
        union arg a = { 0 };
        if (sp.type != NONE) a = positional > 0 ? args[sp.arg] : fetch(sp.type, ap);
        errno = 0;
        n = put_spec(o, &sp, a, saved_errno);
        if (n < 0) {
            if (errno == EILSEQ) return -1;
            goto overflow;
        }
        errno = saved_errno;
        if (__builtin_add_overflow(total, n, &total)) goto overflow;
    }
    return total;
overflow:
    errno = EOVERFLOW;
    return -1;
}

/* --- Entry points -------------------------------------------------------- */
int vfprintf(FILE *restrict f, const char *restrict fmt, va_list ap)
{
    unsigned char temp[256];
    va_list copy;
    FLOCK(f);
    va_copy(copy, ap);
    /* One message on an unbuffered stream should be one write. */
    unsigned char *old_buf = f->buf;
    size_t old_size = f->size;
    int unbuffered = (f->flags & (F_UNBUF | F_CANWRITE)) == (F_UNBUF | F_CANWRITE);
    if (unbuffered) {
        __stdio_prepare_write(f);
        f->buf = f->wpos = temp;
        f->size = sizeof(temp);
        f->wend = temp + sizeof(temp);
        f->flags &= ~(unsigned)F_UNBUF;
    }
    unsigned had_error = f->flags & F_ERR;
    f->flags &= ~(unsigned)F_ERR;
    struct out o = { .f = f };
    int r = __stdio_prepare_write(f) ? -1 : format(&o, fmt, &copy);
    if (unbuffered) {
        __stdio_flush(f);
        f->buf = f->wpos = f->wend = f->rpos = f->rend = old_buf;
        f->size = old_size;
        f->flags |= F_UNBUF;
    }
    if (f->flags & F_ERR) r = -1;
    f->flags |= had_error;
    va_end(copy);
    FUNLOCK(f);
    return r;
}
int vsnprintf(char *restrict s, size_t n, const char *restrict fmt, va_list ap)
{
    char dummy;
    struct out o = { .s = n ? s : &dummy, .room = n ? n - 1 : 0 };
    va_list copy;
    va_copy(copy, ap);
    int r = format(&o, fmt, &copy);
    va_end(copy);
    *o.s = 0;
    return r;
}
int vsprintf(char *restrict s, const char *restrict fmt, va_list ap)
{
    size_t room = SIZE_MAX - (uintptr_t)s;      /* up to the end of memory */
    return vsnprintf(s, room > INT_MAX ? INT_MAX : room, fmt, ap);
}
int vasprintf(char **restrict s, const char *restrict fmt, va_list ap)
{
    char small[128];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(small, sizeof(small), fmt, copy);
    va_end(copy);
    *s = 0;
    if (n < 0 || !(*s = malloc((size_t)n + 1))) return -1;
    if (n < (int)sizeof(small)) memcpy(*s, small, (size_t)n + 1);
    else vsnprintf(*s, (size_t)n + 1, fmt, ap);
    return n;
}
int vdprintf(int fd, const char *restrict fmt, va_list ap)
{
    char small[256], *big = 0;
    int n = vsnprintf(small, sizeof(small), fmt, ap);
    if (n < 0) return -1;
    if (n >= (int)sizeof(small) && vasprintf(&big, fmt, ap) < 0) return -1;
    for (int done = 0; done < n;) {
        long w = SC(SYS_write, fd, (big ? big : small) + done, n - done);
        if (w == -EINTR) continue;
        if (w <= 0) {
            free(big);
            errno = w ? (int)-w : EIO;
            return -1;
        }
        done += (int)w;
    }
    free(big);
    return n;
}
int vprintf(const char *restrict fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }

#define FORWARD(call)                                                          \
    {                                                                          \
        va_list ap;                                                            \
        va_start(ap, fmt);                                                     \
        int r = call;                                                          \
        va_end(ap);                                                            \
        return r;                                                              \
    }
int printf(const char *restrict fmt, ...) FORWARD(vfprintf(stdout, fmt, ap))
int fprintf(FILE *restrict f, const char *restrict fmt, ...) FORWARD(vfprintf(f, fmt, ap))
int dprintf(int fd, const char *restrict fmt, ...) FORWARD(vdprintf(fd, fmt, ap))
int sprintf(char *restrict s, const char *restrict fmt, ...) FORWARD(vsprintf(s, fmt, ap))
int snprintf(char *restrict s, size_t n, const char *restrict fmt, ...)
    FORWARD(vsnprintf(s, n, fmt, ap))
int asprintf(char **restrict s, const char *restrict fmt, ...) FORWARD(vasprintf(s, fmt, ap))
