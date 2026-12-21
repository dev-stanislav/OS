#ifndef _REGEX_H
#define _REGEX_H

#include <sys/types.h>

typedef ptrdiff_t regoff_t;
typedef struct {
    size_t re_nsub;
    void *__opaque;
} regex_t;
typedef struct {
    regoff_t rm_so, rm_eo;
} regmatch_t;

#define REG_EXTENDED 1
#define REG_ICASE 2
#define REG_NEWLINE 4
#define REG_NOSUB 8

#define REG_NOTBOL 1
#define REG_NOTEOL 2

#define REG_OK 0
#define REG_NOMATCH 1
#define REG_BADPAT 2
#define REG_ECOLLATE 3
#define REG_ECTYPE 4
#define REG_EESCAPE 5
#define REG_ESUBREG 6
#define REG_EBRACK 7
#define REG_EPAREN 8
#define REG_EBRACE 9
#define REG_BADBR 10
#define REG_ERANGE 11
#define REG_ESPACE 12
#define REG_BADRPT 13

__BEGIN_DECLS
/* Matching takes time proportional to pattern * text; only patterns with back
 * references backtrack, with a step limit after which regexec() returns
 * REG_ESPACE instead of running for ever. */
int regcomp(regex_t *__restrict re, const char *__restrict pattern, int flags);
int regexec(const regex_t *__restrict re, const char *__restrict text, size_t n,
            regmatch_t *__restrict match, int flags);
void regfree(regex_t *re);
size_t regerror(int code, const regex_t *__restrict re, char *__restrict buf, size_t size);
__END_DECLS

#endif
