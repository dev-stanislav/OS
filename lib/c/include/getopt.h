#ifndef _GETOPT_H
#define _GETOPT_H

#include <sys/cdefs.h>

struct option {
    const char *name;
    int has_arg;
    int *flag;
    int val;
};
#define no_argument 0
#define required_argument 1
#define optional_argument 2

__BEGIN_DECLS
extern char *optarg;
extern int optind, opterr, optopt;
/* Operands are moved behind the options (GNU behaviour) unless `opts` starts
 * with '+' or POSIXLY_CORRECT is set; '-' returns operands as option 1.
 * optind = 0 restarts scanning. */
int getopt(int argc, char *const argv[], const char *opts);
int getopt_long(int argc, char *const argv[], const char *opts,
                const struct option *longopts, int *index);
int getopt_long_only(int argc, char *const argv[], const char *opts,
                     const struct option *longopts, int *index);
__END_DECLS

#endif
