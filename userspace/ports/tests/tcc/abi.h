/* Calls between code of two compilers: abi_callee.c is compiled by one, and
 * abi_caller.c by the other. */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct { char c; } S1;
typedef struct { char c[3]; } S3;
typedef struct { short a; char b; } S4;
typedef struct { int a, b; } S8;
typedef struct { int a, b, c; } S12;
typedef struct { long long a, b; } S16;
typedef struct { void *p; char c[sizeof(void *)]; } SP;
typedef struct { int a[10]; } S40;
typedef struct { char c[17]; } S17;
typedef struct { float x; } F1;
typedef struct { float x, y; } F2;
typedef struct { float x, y, z; } F3;
typedef struct { float x, y, z, w; } F4;
typedef struct { double x; } D1;
typedef struct { double x, y; } D2;
typedef struct { double x, y, z; } D3;
typedef struct { long double x; } L1;
typedef union { int i; double d; } U8;
typedef struct { S8 in; int k; } N12;
typedef struct { float v[2]; } A2;
typedef struct { float v[4]; } A4;
typedef struct { double v[2]; } AD;
/* On x86_64 each half of these has its own kind of register.  No padding: the
 * test compares all bytes. */
typedef struct { long l; double d; } M1;
typedef struct { double d; long l; } M2;
typedef struct { float f; int i; long l; } M3;
typedef struct { long l; float f, g; } M4;
typedef struct { int i, j; float f; } M5;
typedef struct { float f, g; int i; } M6;
typedef struct { F2 position; short id[4]; } M7;
typedef struct { unsigned a : 12, b : 20; float f; double d; } M8;
typedef union { M1 m; A4 a; } M9;
typedef struct __attribute__((packed)) { char c; double d; int i; } P1;
typedef struct {
    unsigned a : 3, b : 5;
    signed c : 7;
    unsigned long long d : 37;
    unsigned char e : 2;
    int : 0;
    bool f : 1;
    short g : 9;
} Bits;

typedef int Callback(int a, double b, void *context);

#define EACH_STRUCT(X) X(S1) X(S3) X(S4) X(S8) X(S12) X(S16) X(SP) X(S40) X(S17) X(F1) X(F2) X(F3) \
    X(F4) X(D1) X(D2) X(D3) X(L1) X(U8) X(N12) X(A2) X(A4) X(AD) X(M1) X(M2) X(M3) X(M4) X(M5) X(M6) \
    X(M7) X(M8) X(M9) X(P1)
#define PROTOTYPES(T)                                                          \
    T return_##T(int seed);                                                    \
    unsigned take_##T(T v);                                                    \
    unsigned take_many_##T(int a, T v, double b, T w, long long c, T x, float d, T y, char e); \
    T *address_##T(int seed);
EACH_STRUCT(PROTOTYPES)

/* Fills an object with a pattern of valid numbers, checksums it. */
void fill(void *object, int size, int seed);
unsigned sum(const void *object, int size);

int many_ints(int a, long b, char c, short d, unsigned char e, long long f, int g, unsigned h, long i, int j);
double many_doubles(double a, float b, double c, float d, double e, double f, double g, float h, double i, float j);
double mixed(int a, double b, long long c, float d, char e, long double f, short g, double h, unsigned i, float j,
             long k, double l, int m, void *n, double o, double p, double q, double r);
signed char return_char(int v);
unsigned char return_uchar(int v);
short return_short(int v);
bool return_bool(int v);
long long return_long_long(int v);
float return_float(int v);
double return_double(int v);
long double return_long_double(int v);
int take_small(signed char a, unsigned char b, short c, unsigned short d, bool e);
int call(Callback *callback, void *context);
Callback *get_callback(void);
int variadic(const char *types, ...);
S40 variadic_struct(const char *types, ...);
int variadic_list(const char *types, va_list ap);
void set_bits(Bits *bits);
int get_bits(const Bits *bits);
extern int shared_number;
extern const char shared_text[];
extern struct Shared { int a; char b; } shared_struct;
extern int common_number;
