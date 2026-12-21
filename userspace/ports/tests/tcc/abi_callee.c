#include "abi.h"

int shared_number = 5;
const char shared_text[] = "shared";
struct Shared shared_struct = { 77, 'x' };
int common_number;

void fill(void *object, int size, int seed)
{
    unsigned char *p = object;
    for (int i = 0; i < size; i++) p[i] = (unsigned char)(seed * 7 + i * 3) % 64 + 1;
}
unsigned sum(const void *object, int size)
{
    const unsigned char *p = object;
    unsigned s = 0;
    for (int i = 0; i < size; i++) s = s * 31 + p[i];
    return s;
}

/* Only the bytes with data: 10 of a long double, no padding. */
#define SIZE(T) (sizeof(T) == sizeof(L1) && _Alignof(T) == _Alignof(L1) ? 10 : (int)sizeof(T))
#define FUNCTIONS(T)                                                           \
    T return_##T(int seed)                                                     \
    {                                                                          \
        T v;                                                                   \
        fill(&v, SIZE(T), seed);                                               \
        return v;                                                              \
    }                                                                          \
    T *address_##T(int seed)                                                   \
    {                                                                          \
        static T v;                                                            \
        fill(&v, SIZE(T), seed);                                               \
        return &v;                                                             \
    }                                                                          \
    unsigned take_##T(T v) { return sum(&v, SIZE(T)); }                        \
    unsigned take_many_##T(int a, T v, double b, T w, long long c, T x, float d, T y, char e) \
    {                                                                          \
        return sum(&v, SIZE(T)) + 3 * sum(&w, SIZE(T)) + 5 * sum(&x, SIZE(T)) + 7 * sum(&y, SIZE(T)) + \
            (unsigned)(a + 10 * b + 100 * c + 1000 * d + 10000 * e);           \
    }
EACH_STRUCT(FUNCTIONS)

int many_ints(int a, long b, char c, short d, unsigned char e, long long f, int g, unsigned h, long i, int j)
{
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j;
}
double many_doubles(double a, float b, double c, float d, double e, double f, double g, float h, double i, float j)
{
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j;
}
double mixed(int a, double b, long long c, float d, char e, long double f, short g, double h, unsigned i, float j,
             long k, double l, int m, void *n, double o, double p, double q, double r)
{
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j + 11 * k + 12 * l + 13 * m +
        (n == &shared_number) + 14 * o + 15 * p + 16 * q + 17 * r;
}
signed char return_char(int v) { return (signed char)v; }
unsigned char return_uchar(int v) { return (unsigned char)v; }
short return_short(int v) { return (short)v; }
bool return_bool(int v) { return v & 0x300; }
long long return_long_long(int v) { return v * 0x100000001LL; }
float return_float(int v) { return v / 4.0f; }
double return_double(int v) { return v / 8.0; }
long double return_long_double(int v) { return v / 16.0L; }
int take_small(signed char a, unsigned char b, short c, unsigned short d, bool e)
{
    return a * 2 + b * 3 + c * 5 + d * 7 + e * 11;
}
int call(Callback *callback, void *context) { return callback(1, 2.5, context) + callback(3, 0.5, context); }
static int callback(int a, double b, void *context) { return a * 100 + (int)(b * 10) + *(int *)context; }
Callback *get_callback(void) { return callback; }

int variadic_list(const char *types, va_list ap)
{
    double total = 0;
    va_list copy;
    va_copy(copy, ap);
    for (int round = 1; round <= 2; round++) {
        for (const char *t = types; *t; t++) {
            double v = 0;
            switch (*t) {
            case 'i': v = va_arg(ap, int); break;
            case 'l': v = va_arg(ap, long); break;
            case 'L': v = va_arg(ap, long long); break;
            case 'd': v = va_arg(ap, double); break;
            case 'D': v = va_arg(ap, long double); break;
            case 'p': v = *va_arg(ap, int *); break;
            case '8': { S8 s = va_arg(ap, S8); v = s.a + 2 * s.b; } break;
            case 'c': { S12 s = va_arg(ap, S12); v = s.a + 2 * s.b + 3 * s.c; } break;
            case '4': { S40 s = va_arg(ap, S40); v = s.a[0] + s.a[9]; } break;
            case 'F': { F2 s = va_arg(ap, F2); v = s.x + 2 * s.y; } break;
            case '2': { D2 s = va_arg(ap, D2); v = s.x + 2 * s.y; } break;
            case '1': { M1 s = va_arg(ap, M1); v = s.l + 2 * s.d; } break;
            case '6': { M6 s = va_arg(ap, M6); v = s.f + 2 * s.g + 3 * s.i; } break;
            case 'f': v = va_arg(ap, F4).w; break;
            }
            total = total * 1.5 + round * v;
        }
        if (round == 1) {
            va_end(ap);
            va_copy(ap, copy);
        }
    }
    va_end(copy);
    return (int)total;
}
int variadic(const char *types, ...)
{
    va_list ap;
    int result;
    va_start(ap, types);
    result = variadic_list(types, ap);
    va_end(ap);
    return result;
}
S40 variadic_struct(const char *types, ...)
{
    S40 result = { { 0 } };
    va_list ap;
    va_start(ap, types);
    result.a[9] = variadic_list(types, ap);
    va_end(ap);
    return result;
}
void set_bits(Bits *bits)
{
    bits->a = 5, bits->b = 21, bits->c = -33, bits->d = 0x1234567891ULL, bits->e = 2, bits->f = 1, bits->g = -200;
}
int get_bits(const Bits *bits)
{
    return bits->a == 5 && bits->b == 21 && bits->c == -33 && bits->d == 0x1234567891ULL && bits->e == 2 &&
        bits->f == 1 && bits->g == -200;
}
