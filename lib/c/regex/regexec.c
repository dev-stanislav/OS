/* regexec(): leftmost-longest matching.
 *
 * 1. search() runs all possibilities at once (Thompson's simulation, time
 *    proportional to text * program) and finds the leftmost start and the
 *    longest end.
 * 2. dissect() then walks down the tree and finds where each part of the
 *    expression matched inside that range: every part takes the longest text
 *    that still lets the rest match, from left to right, as POSIX wants.
 *
 * Only expressions with back references backtrack, with a limit on the steps
 * and with the groups of the first of the longest matches. */
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>
#include "regex_impl.h"

struct thread { int pc; regoff_t start; };
struct list {
    int n;
    struct thread *t;
};

struct exec {
    const struct compiled *re;
    const char *text;
    int eflags;
    struct list now, next;
    int *stack;
    unsigned *seen, generation;         /* seen[pc] == generation: is in the list */
    int loop_body;                      /* >= 0: `start` becomes the position there */
    long long budget;                   /* for the exact groups of loops */
    int error;
    regmatch_t *match;
    size_t nmatch;
};

static uint32_t char_before(const char *text, regoff_t pos)
{
    regoff_t from = pos;
    int len;
    if (!pos) return 0;
    while (from > 0 && pos - from < 4 && ((unsigned char)text[--from] & 0xc0) == 0x80) { }
    uint32_t c = next_char(text + from, &len);
    return from + len == pos ? c : 0xdc00u + (unsigned char)text[pos - 1];
}
static int assertion(const struct exec *x, int kind, regoff_t pos)
{
    const char *s = x->text + pos;
    int newline = x->re->flags & REG_NEWLINE, len;
    switch (kind) {
    case BOL: return (!pos && !(x->eflags & REG_NOTBOL)) || (newline && pos && s[-1] == '\n');
    case EOL: return (!*s && !(x->eflags & REG_NOTEOL)) || (newline && *s == '\n');
    case TEXT_START: return !pos && !(x->eflags & REG_NOTBOL);
    case TEXT_END: return !*s && !(x->eflags & REG_NOTEOL);
    }
    int before = __regex_is_word(char_before(x->text, pos)), after = __regex_is_word(next_char(s, &len));
    switch (kind) {
    case WORD_START: return !before && after;
    case WORD_END: return before && !after;
    case WORD_EDGE: return before != after;
    default: return before == after;
    }
}
static int accepts(const struct compiled *re, const struct inst *i, uint32_t c)
{
    if (!c) return 0;
    switch (i->op) {
    case OP_CHAR:
        return c == (uint32_t)i->x || (re->flags & REG_ICASE && (uint32_t)towlower((wint_t)c) == (uint32_t)i->x);
    case OP_ANY: return c != '\n' || !(re->flags & REG_NEWLINE);
    default: return __regex_in_set(&re->sets[i->x], c, re->flags & REG_ICASE);
    }
}

/* Adds pc and everything reachable without reading a character.  The first
 * thread to arrive at an instruction keeps it, so lists stay in the order of
 * preference.  Returns 1 if `end` was reached. */
static int add(struct exec *x, struct list *l, int pc, int end, regoff_t start, regoff_t pos, regoff_t *end_start)
{
    int n = 0, reached = 0;
    x->stack[n++] = pc;
    while (n) {
        pc = x->stack[--n];
        if (x->seen[pc] == x->generation) continue;
        x->seen[pc] = x->generation;
        if (pc == x->loop_body) start = pos;
        if (pc == end) {
            *end_start = start;
            reached = 1;
            continue;
        }
        const struct inst *i = &x->re->insts[pc];
        switch (i->op) {
        case OP_SPLIT: x->stack[n++] = i->x, x->stack[n++] = pc + 1; break;
        case OP_JUMP: x->stack[n++] = i->x; break;
        case OP_ASSERT: if (assertion(x, i->x, pos)) x->stack[n++] = pc + 1; break;
        case OP_NOP: case OP_SAVE: case OP_MARK: case OP_LOOP: x->stack[n++] = pc + 1; break;
        default: l->t[l->n++] = (struct thread){ pc, start }; break;
        }
    }
    return reached;
}
static void step(struct exec *x, uint32_t c, regoff_t after, int end, int *reached, regoff_t *end_start)
{
    x->next.n = 0;
    x->generation++;
    *reached = 0;
    for (int k = 0; k < x->now.n; k++) {
        const struct thread *t = &x->now.t[k];
        if (!accepts(x->re, &x->re->insts[t->pc], c)) continue;
        regoff_t s;
        if (add(x, &x->next, t->pc + 1, end, t->start, after, &s) && !*reached) *reached = 1, *end_start = s;
    }
    struct list swap = x->now;
    x->now = x->next, x->next = swap;
}

/* The leftmost-longest match; `any`: only whether there is one. */
static int search(struct exec *x, regoff_t *so, regoff_t *eo, int any)
{
    const struct compiled *re = x->re;
    regoff_t pos = 0, found = -1, s = 0;
    int end = re->ninsts, reached;
    x->now.n = 0;
    x->generation++;
    for (;;) {
        if (found < 0) {                /* a new attempt starts here, after all others */
            if (!x->now.n && re->use_first) {
                if (re->only_byte >= 0) {
                    const char *hit = strchr(x->text + pos, re->only_byte);
                    if (!hit) return 0;
                    pos = hit - x->text;
                } else {
                    while (x->text[pos] && !re->first[(unsigned char)x->text[pos]]) pos++;
                    if (!x->text[pos]) return 0;
                }
            }
            if (!re->use_first || re->first[(unsigned char)x->text[pos]])
                if (add(x, &x->now, 0, end, pos, pos, &s)) *so = found = s, *eo = pos;
        }
        if (found >= 0 && any) return 1;
        if (found >= 0) {               /* later starts have lost */
            int keep = 0;
            for (int k = 0; k < x->now.n; k++) if (x->now.t[k].start <= found) x->now.t[keep++] = x->now.t[k];
            x->now.n = keep;
            if (!keep) return 1;
        }
        int len;
        uint32_t c = next_char(x->text + pos, &len);
        if (!c) return found >= 0;
        pos += len;
        step(x, c, pos, end, &reached, &s);
        if (reached && (found < 0 || s <= found)) *so = found = s, *eo = pos;
    }
}

#define BIT(set, i) ((set)[(i) >> 3] >> ((i) & 7) & 1)

/* Runs the code from `pc` to `end` over text[from, to). */

/* Marks all positions where a match from `from` can end. */
static void mark_ends(struct exec *x, int pc, int end, regoff_t from, regoff_t to, unsigned char *set)
{
    regoff_t pos = from, s;
    int reached;
    memset(set, 0, (size_t)(to - from) / 8 + 1);
    x->now.n = 0;
    x->generation++;
    reached = add(x, &x->now, pc, end, from, pos, &s);
    for (;;) {
        if (reached) set[(pos - from) >> 3] |= (unsigned char)(1 << ((pos - from) & 7));
        if (pos >= to || !x->now.n) return;
        int len;
        uint32_t c = next_char(x->text + pos, &len);
        x->budget -= x->now.n + 1;
        pos += len;
        step(x, c, pos, end, &reached, &s);
    }
}
/* The latest start in `set` (NULL: only `from`) for a match that ends exactly at
 * `to`, or -1. */
static regoff_t latest_start(struct exec *x, int pc, int end, regoff_t from, regoff_t to, const unsigned char *set)
{
    regoff_t pos = from, s = -1, result = -1;
    int reached = 0;
    x->now.n = 0;
    for (;;) {
        if (set ? BIT(set, pos - from) : pos == from) {
            /* The new thread is the preferred one, so it goes first. */
            struct list old = x->now, fresh = { 0, x->next.t };
            regoff_t s2;
            x->generation++;
            if (add(x, &fresh, pc, end, pos, pos, &s2)) reached = 1, s = s2;
            for (int k = 0; k < old.n; k++)
                if (x->seen[old.t[k].pc] != x->generation) fresh.t[fresh.n++] = old.t[k];
            x->now = fresh, x->next = old;
        }
        if (pos >= to) {
            if (reached) result = s;
            return result;
        }
        if (!x->now.n && !set) return -1;
        int len;
        uint32_t c = next_char(x->text + pos, &len);
        x->budget -= x->now.n + 1;
        pos += len;
        step(x, c, pos, end, &reached, &s);
    }
}

/* Forgets the groups inside a node. */
static void clear(struct exec *x, int n)
{
    const struct node *v = x->re->nodes;
    if (v[n].type == GROUP && (size_t)v[n].value < x->nmatch)
        x->match[v[n].value] = (regmatch_t){ -1, -1 };
    if (v[n].has_group)
        for (int c = v[n].child; c >= 0; c = v[c].next) clear(x, c);
}

/* Node n, whose code is at pc, matched text[from, to): finds its groups. */
static void dissect(struct exec *x, int n, int pc, regoff_t from, regoff_t to)
{
    const struct node *v = x->re->nodes, *node = &v[n];
    int end = pc + node->len;
    if (!node->has_group || x->error) return;
    if (node->type == GROUP) {
        if ((size_t)node->value < x->nmatch) x->match[node->value] = (regmatch_t){ from, to };
        dissect(x, node->child, pc + 1, from, to);
        return;
    }
    if (node->type == ALT) {
        for (int c = node->child; c >= 0; c = v[c].next) {
            int split = v[c].next >= 0;
            if (!split || latest_start(x, pc + 1, pc + 1 + v[c].len, from, to, NULL) >= 0) {
                dissect(x, c, pc + split, from, to);
                return;
            }
            pc += v[c].len + 2;
        }
        return;
    }
    unsigned char small[64], *set = small;
    if ((size_t)(to - from) / 8 + 1 > sizeof(small) && !(set = malloc((size_t)(to - from) / 8 + 1))) {
        x->error = REG_ESPACE;
        return;
    }
    if (node->type == CAT) {
        for (int c = node->child; c >= 0; c = v[c].next) {
            regoff_t mid = to;
            if (v[c].next >= 0) {
                mark_ends(x, pc, pc + v[c].len, from, to, set);
                mid = latest_start(x, pc + v[c].len, end, from, to, set);
                if (mid < 0) break;
            }
            dissect(x, c, pc, from, mid);
            pc += v[c].len;
            from = mid;
        }
    } else {                            /* REPEAT */
        int body = node->child, once = v[body].len;
        for (int i = 0; node->max < 0 || i < node->max; i++) {
            /* The code of this repetition and of the ones after it. */
            int must = i < node->min, here, rest;
            if (must) here = pc + i * once, rest = here + once;
            else if (node->max < 0) rest = pc + node->min * once, here = rest + 2;
            else here = pc + node->min * once + (i - node->min) * (once + 1) + 1, rest = here + once;
            if (from == to && !must) {
                /* "(a*)*" matches the empty string with one empty repetition. */
                if (!i && latest_start(x, here, here + once, from, to, NULL) >= 0) dissect(x, body, here, from, to);
                break;
            }
            regoff_t mid;
            if (!must && node->max < 0 && x->budget < 0) {
                /* A long loop: find the last repetition in one run.  Its start
                 * can differ from the exact answer in ambiguous cases. */
                x->loop_body = here;
                mid = latest_start(x, rest, end, from, to, NULL);
                x->loop_body = -1;
                if (mid >= from) clear(x, body), dissect(x, body, here, mid, to);
                break;
            }
            mark_ends(x, here, here + once, from, to, set);
            if (!must) set[0] &= 0xfe;  /* each optional repetition takes something */
            mid = latest_start(x, rest, end, from, to, set);
            if (mid < 0) break;
            if (mid == to) {            /* only the last repetition counts */
                clear(x, body);
                dissect(x, body, here, from, to);
            }
            from = mid;
        }
    }
    if (set != small) free(set);
}

/* --- Back references ----------------------------------------------------- */
struct undo { int pc, slot; regoff_t pos; };    /* slot >= 0: restore it to pos */

static int backtrack(struct exec *x, regoff_t *so, regoff_t *eo, regoff_t *best)
{
    const struct compiled *re = x->re;
    size_t size = 256, n = 0;
    struct undo *stack = malloc(size * sizeof(*stack));
    regoff_t *slot = malloc((size_t)re->nslots * sizeof(*slot));
    int result = REG_NOMATCH;
    long steps = 0;
    if (!stack || !slot) goto no_memory;
#define PUSH(p, k, where)                                                      \
    do {                                                                       \
        if (n == size) {                                                       \
            struct undo *new = size > 1 << 20 ? NULL : reallocarray(stack, size *= 2, sizeof(*stack)); \
            if (!new) goto no_memory;                                          \
            stack = new;                                                       \
        }                                                                      \
        stack[n++] = (struct undo){ p, k, where };                             \
    } while (0)
    for (regoff_t start = 0;; start++) {
        for (int k = 0; k < re->nslots; k++) slot[k] = -1;
        *eo = -1;
        PUSH(0, -1, start);
        while (n) {
            struct undo u = stack[--n];
            if (u.slot >= 0) {
                slot[u.slot] = u.pos;
                continue;
            }
            int pc = u.pc, len;
            regoff_t pos = u.pos;
            for (;; pc++) {
                const struct inst *i = &re->insts[pc];
                if (++steps > MAX_STEPS) goto no_memory;
                if (i->op == OP_JUMP) {
                    pc = i->x - 1;
                } else if (i->op == OP_SPLIT) {
                    PUSH(i->x, -1, pos);
                } else if (i->op == OP_SAVE || i->op == OP_MARK) {
                    int k = i->op == OP_SAVE ? i->x : i->slot;
                    PUSH(0, k, slot[k]);
                    slot[k] = pos;
                } else if (i->op == OP_LOOP) {
                    if (slot[i->slot] == pos) pc = i->x - 1;
                } else if (i->op == OP_ASSERT) {
                    if (!assertion(x, i->x, pos)) break;
                } else if (i->op == OP_BACKREF) {
                    regoff_t from = slot[2 * i->x], to = slot[2 * i->x + 1];
                    if (from < 0 || to < from) break;
                    size_t count = (size_t)(to - from);
                    if ((re->flags & REG_ICASE ? strncasecmp : strncmp)(x->text + from, x->text + pos, count)) break;
                    pos += to - from;
                    steps += to - from;
                } else if (i->op == OP_END) {
                    if (pos > *eo) {
                        *eo = pos;
                        memcpy(best, slot, (size_t)re->nslots * sizeof(*slot));
                    }
                    break;
                } else if (i->op != OP_NOP) {
                    uint32_t c = next_char(x->text + pos, &len);
                    if (!accepts(re, i, c)) break;
                    pos += len;
                }
            }
        }
        if (*eo >= 0) {
            *so = start;
            result = 0;
            break;
        }
        if (!x->text[start]) break;
        while (((unsigned char)x->text[start + 1] & 0xc0) == 0x80) start++;
    }
    if (0) {
no_memory:
        result = REG_ESPACE;
    }
    free(stack);
    free(slot);
    return result;
}

int regexec(const regex_t *restrict preg, const char *restrict text, size_t nmatch,
            regmatch_t *restrict match, int eflags)
{
    const struct compiled *re = preg->__opaque;
    size_t size = (size_t)re->ninsts + 1;
    regoff_t so = -1, eo = -1;
    int result;
    if (re->flags & REG_NOSUB) nmatch = 0;
    struct exec x = { .re = re, .text = text, .eflags = eflags, .loop_body = -1, .match = match, .nmatch = nmatch,
                      .budget = 3000000 };
    if (re->has_backref) {
        regoff_t *slot = malloc((size_t)re->nslots * sizeof(*slot));
        if (!slot) return REG_ESPACE;
        result = backtrack(&x, &so, &eo, slot);
        for (size_t i = 0; !result && i < nmatch; i++) {
            match[i] = (regmatch_t){ -1, -1 };
            if (i && i <= (size_t)re->groups && slot[2 * i + 1] >= 0)
                match[i] = (regmatch_t){ slot[2 * i], slot[2 * i + 1] };
        }
        free(slot);
        if (!result && nmatch) match[0] = (regmatch_t){ so, eo };
        return result;
    }

    /* Two lists of threads, the stack of add() and the marks in one block. */
    _Alignas(16) char small[4096], *mem = small;
    size_t need = size * (2 * sizeof(struct thread) + 2 * sizeof(int) + sizeof(unsigned));
    if (need > sizeof(small) && !(mem = malloc(need))) return REG_ESPACE;
    x.now.t = (struct thread *)(void *)mem;
    x.next.t = x.now.t + size;
    x.stack = (int *)(x.next.t + size);
    x.seen = (unsigned *)(x.stack + 2 * size);
    memset(x.seen, 0, size * sizeof(unsigned));
    result = search(&x, &so, &eo, !nmatch) ? 0 : REG_NOMATCH;
    if (!result && nmatch) {
        for (size_t i = 0; i < nmatch; i++) match[i] = (regmatch_t){ -1, -1 };
        match[0] = (regmatch_t){ so, eo };
        if (nmatch > 1) dissect(&x, re->root, 0, so, eo);
        result = x.error;
    }
    if (mem != small) free(mem);
    return result;
}
