/* Compiled regular expressions: see regex/regcomp.c. */
#ifndef REGEX_IMPL_H
#define REGEX_IMPL_H

#include "libc.h"
#include <regex.h>
#include <wctype.h>

#define MAX_PROGRAM 20000               /* instructions after expanding {m,n} */
#define MAX_DEPTH 250                   /* nested parentheses */
#define MAX_STEPS 5000000               /* backtracking for back references */

enum node_type { EMPTY, CHAR, ANY, SET, ASSERTION, GROUP, CAT, ALT, REPEAT, BACKREF };
enum { BOL = 1, EOL, TEXT_START, TEXT_END, WORD_START, WORD_END, WORD_EDGE, NOT_WORD_EDGE };

/* The expression as a tree; children are linked with `next`. */
struct node {
    unsigned char type, has_group;
    int child, next;                    /* index or -1 */
    int len;                            /* instructions of its code */
    int min, max;                       /* REPEAT; max -1: no limit */
    int value;                          /* character, set, assertion, group number */
};

/* The program for the simulation. */
enum op { OP_CHAR, OP_ANY, OP_SET, OP_ASSERT, OP_SPLIT, OP_JUMP, OP_NOP,
          OP_SAVE, OP_MARK, OP_LOOP, OP_BACKREF, OP_END };
struct inst {
    unsigned char op;
    unsigned char spare;
    short slot;
    int x;                              /* target, character, set ... */
};

struct range { uint32_t from, to; };
struct set {
    uint32_t ascii[4];                  /* the complete answer for c < 128 */
    int negate, nranges, nclasses;
    struct range *ranges;
    wctype_t classes[12];
};

struct compiled {
    int flags, groups, root, nnodes, nsets, ninsts, nslots, has_backref;
    struct node *nodes;
    struct set *sets;
    struct inst *insts;
    unsigned char first[256];           /* bytes that can start a match */
    int use_first, only_byte;           /* only_byte: exactly one, or -1 */
};

/* One character; bytes that are not UTF-8 become 0xDC00 + byte, which valid
 * text never contains: they match themselves, "." and [^...]. */
static inline uint32_t next_char(const char *s, int *len)
{
    uint32_t c;
    *len = 1;
    if ((unsigned char)*s < 0x80) return (unsigned char)*s;
    int n = __utf8_decode(s, 4, &c);
    if (n > 0) return *len = n, c;
    return 0xdc00u + (unsigned char)*s;
}
hidden int __regex_in_set(const struct set *set, uint32_t c, int icase);
hidden int __regex_is_word(uint32_t c);

#endif
