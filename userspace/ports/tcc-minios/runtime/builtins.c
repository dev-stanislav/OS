/* libtcc1.a: functions that programs compiled by tcc need besides the C
 * library, which already has the 64-bit arithmetic of i686.  The names are
 * fixed by the compiler or defined in ../predefs.c. */
#include <stdint.h>

typedef unsigned long long u64;

unsigned __tcc_bswap32(unsigned v);
u64 __tcc_bswap64(u64 v);
int __tcc_clz(u64 v);
int __tcc_ctz(u64 v);
int __tcc_ffs(u64 v);
int __tcc_popcount(u64 v);
int __tcc_parity(u64 v);
int __tcc_fclassf(float x);
int __tcc_fclass(double x);
int __tcc_fclassl(long double x);
int __tcc_fselect(int number, int nan, int infinite, int normal, int subnormal, int zero);
int __tcc_fcompare(long double x, long double y);

unsigned __tcc_bswap32(unsigned v) { return __builtin_bswap32(v); }
u64 __tcc_bswap64(u64 v) { return __builtin_bswap64(v); }
int __tcc_clz(u64 v) { return __builtin_clzll(v); }
int __tcc_ctz(u64 v) { return __builtin_ctzll(v); }
int __tcc_ffs(u64 v) { return __builtin_ffsll((long long)v); }
int __tcc_popcount(u64 v) { return __builtin_popcountll(v); }
int __tcc_parity(u64 v) { return __builtin_parityll(v); }

/* 0 NaN, 1 infinite, 2 normal, 3 subnormal, 4 zero; + 8 for a negative sign. */
#define CLASS(x) (__builtin_fpclassify(0, 1, 2, 3, 4, x) | (__builtin_signbit(x) ? 8 : 0))
int __tcc_fclassf(float x) { return CLASS(x); }
int __tcc_fclass(double x) { return CLASS(x); }
int __tcc_fclassl(long double x) { return CLASS(x); }
int __tcc_fselect(int number, int nan, int infinite, int normal, int subnormal, int zero)
{
    return number == 0 ? nan : number == 1 ? infinite : number == 2 ? normal
        : number == 3 ? subnormal : zero;
}
int __tcc_fcompare(long double x, long double y)
{
    return __builtin_islessequal(x, y) | __builtin_isgreaterequal(x, y) << 1;
}

#ifdef __x86_64__
float __floatundisf(u64 v);
double __floatundidf(u64 v);
long double __floatundixf(u64 v);
u64 __fixunssfdi(float x);
u64 __fixunsdfdi(double x);
u64 __fixunsxfdi(long double x);

float __floatundisf(u64 v) { return (float)v; }
double __floatundidf(u64 v) { return (double)v; }
long double __floatundixf(u64 v) { return (long double)v; }
u64 __fixunssfdi(float x) { return (u64)x; }
u64 __fixunsdfdi(double x) { return (u64)x; }
u64 __fixunsxfdi(long double x) { return (u64)x; }

/* va_arg() of the System V ABI.  `where` is the class that the compiler found
 * for the type: 0 integer registers, 1 SSE registers, 2 memory; for
 * __va_arg_mixed() 3 one integer and one SSE register, 4 the other order. */
struct va_list_state {
    unsigned gp_offset, fp_offset;
    char *overflow, *registers;
};
void *__va_arg(struct va_list_state *ap, int where, int size, int align);
void *__va_arg_mixed(struct va_list_state *ap, int where, int size, u64 copy[2]);

void *__va_arg(struct va_list_state *ap, int where, int size, int align)
{
    unsigned bytes = ((unsigned)size + 7) & ~7u;
    char *result;
    if (where == 0 && ap->gp_offset + bytes <= 48) {
        result = ap->registers + ap->gp_offset;
        ap->gp_offset += bytes;
        return result;
    }
    if (where == 1 && ap->fp_offset + 2 * bytes <= 176) {
        /* 16 bytes for each register, the values are in the lower halves */
        u64 *value = (u64 *)(void *)(ap->registers + ap->fp_offset);
        if (bytes == 16) value[1] = value[2];
        ap->fp_offset += 2 * bytes;
        return value;
    }
    result = ap->overflow;
    if (align > 8) result += -(uintptr_t)result & ((uintptr_t)align - 1);
    ap->overflow = result + bytes;
    return result;
}
void *__va_arg_mixed(struct va_list_state *ap, int where, int size, u64 copy[2])
{
    if (ap->gp_offset + 8 > 48 || ap->fp_offset + 16 > 176) return __va_arg(ap, 2, size, 8);
    copy[where == 4] = *(u64 *)(void *)(ap->registers + ap->gp_offset);
    copy[where == 3] = *(u64 *)(void *)(ap->registers + ap->fp_offset);
    ap->gp_offset += 8;
    ap->fp_offset += 16;
    return copy;
}
#endif
