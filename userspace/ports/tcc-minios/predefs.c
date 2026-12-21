/* Declarations and macros that every C file compiled by tcc starts with: the
 * compiler builtins that the headers of MiniOS and portable programs use.
 * The functions are in runtime/builtins.c (libtcc1.a).
 *
 * This file is part of the MiniOS port of the Tiny C Compiler and may be used
 * under the GNU LGPL, version 2.1 or later, see ../tcc/COPYING. */
#include "tcc.h"

#define BITS(name)                                                             \
    "int __tcc_" name "(unsigned long long);\n"                                \
    "#define __builtin_" name "(x) __tcc_" name "((unsigned)(x))\n"            \
    "#define __builtin_" name "l(x) __tcc_" name "((unsigned long)(x))\n"      \
    "#define __builtin_" name "ll(x) __tcc_" name "(x)\n"
/* __tcc_fcompare(x, y) returns (x <= y) | (x >= y) << 1. */
#define COMPARE(name, test)                                                    \
    "#define __builtin_" name "(x,y) (__tcc_fcompare(x,y)" test ")\n"

const char minios_predefs[] =
    /* types that other compilers also name in macros */
    "#define __INTPTR_TYPE__ __PTRDIFF_TYPE__\n"
    "#define __UINTPTR_TYPE__ __SIZE_TYPE__\n"
    "#define __INT32_TYPE__ int\n"
    "#define __UINT32_TYPE__ unsigned int\n"
#if LONG_SIZE == 8
    "#define __INT64_TYPE__ long int\n"
    "#define __UINT64_TYPE__ long unsigned int\n"
#else
    "#define __INT64_TYPE__ long long int\n"
    "#define __UINT64_TYPE__ long long unsigned int\n"
#endif
    "#define __FLT_EVAL_METHOD__ "
#if defined TCC_TARGET_I386
    "2\n"
#else
    "0\n"
#endif

    /* byte order: constant expressions stay constant */
    "unsigned __tcc_bswap32(unsigned);\n"
    "unsigned long long __tcc_bswap64(unsigned long long);\n"
    "#define __tcc_cswap32(x) (((x)&255u)<<24|((x)&65280u)<<8|((x)>>8&65280u)|((x)>>24&255u))\n"
    "#define __builtin_bswap16(x) ((unsigned short)(__builtin_bswap32(x)>>16))\n"
    "#define __builtin_bswap32(x) __builtin_choose_expr(__builtin_constant_p(x),"
        "__tcc_cswap32((unsigned)(x)),__tcc_bswap32(x))\n"
    "#define __builtin_bswap64(x) __builtin_choose_expr(__builtin_constant_p(x),"
        "(unsigned long long)__tcc_cswap32((unsigned)(x))<<32"
        "|__tcc_cswap32((unsigned)((unsigned long long)(x)>>32)),__tcc_bswap64(x))\n"

    /* floating point */
    "#define __builtin_inff() 1e50f\n"
    "#define __builtin_inf() 1e5000\n"
    "#define __builtin_infl() 1e5000L\n"
    "#define __builtin_huge_valf() 1e50f\n"
    "#define __builtin_huge_val() 1e5000\n"
    "#define __builtin_huge_vall() 1e5000L\n"
    "int __tcc_fclassf(float);\n"
    "int __tcc_fclass(double);\n"
    "int __tcc_fclassl(long double);\n"
    "int __tcc_fselect(int,int,int,int,int,int);\n"
    "int __tcc_fcompare(long double,long double);\n"
    "#define __tcc_fc(x) (sizeof(x)==4?__tcc_fclassf(x):sizeof(x)==8?__tcc_fclass(x):__tcc_fclassl(x))\n"
    "#define __builtin_isnan(x) ((__tcc_fc(x)&7)==0)\n"
    "#define __builtin_isinf(x) ((__tcc_fc(x)&7)==1)\n"
    "#define __builtin_isnormal(x) ((__tcc_fc(x)&7)==2)\n"
    "#define __builtin_isfinite(x) ((__tcc_fc(x)&7)>=2)\n"
    "#define __builtin_signbit(x) (__tcc_fc(x)>>3)\n"
    "#define __builtin_fpclassify(n,i,o,s,z,x) __tcc_fselect(__tcc_fc(x)&7,n,i,o,s,z)\n"
    COMPARE("isless", "==1") COMPARE("islessequal", "&1") COMPARE("islessgreater", "%3!=0")
    COMPARE("isgreater", "==2") COMPARE("isgreaterequal", ">>1") COMPARE("isunordered", "==0")

    BITS("ctz") BITS("ffs") BITS("popcount") BITS("parity")
    "int __tcc_clz(unsigned long long);\n"
    "#define __builtin_clz(x) (__tcc_clz((unsigned)(x))-32)\n"
    "#define __builtin_clzl(x) (__tcc_clz((unsigned long)(x))-64+8*__SIZEOF_LONG__)\n"
    "#define __builtin_clzll(x) __tcc_clz(x)\n"
    "#define __builtin_unreachable() ((void)0)\n"
    "#define __builtin_trap() __builtin_abort()\n";
