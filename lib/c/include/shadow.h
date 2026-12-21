#ifndef _SHADOW_H
#define _SHADOW_H

#include <stdio.h>
#include <sys/types.h>

struct spwd {
    char *sp_namp, *sp_pwdp;
    long sp_lstchg, sp_min, sp_max, sp_warn, sp_inact, sp_expire;   /* -1 = empty */
    unsigned long sp_flag;
};

__BEGIN_DECLS
struct spwd *getspnam(const char *name);
int getspnam_r(const char *name, struct spwd *sp, char *buf, size_t size,
               struct spwd **result);
struct spwd *getspent(void);
struct spwd *fgetspent(FILE *f);
int putspent(const struct spwd *sp, FILE *f);
void setspent(void);
void endspent(void);
__END_DECLS

#endif
