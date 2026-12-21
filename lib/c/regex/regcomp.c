/* regcomp(): POSIX regular expressions with the usual GNU extensions
 * (\| \+ \? in basic ones; \< \> \b \B \w \W \s \S \` \' and back references in
 * both).
 *
 * The expression becomes a tree and a small program.  The code of a node is a
 * contiguous piece of the program whose size only depends on the node, so
 * regexec() can run any part of the expression alone to find the groups:
 *
 *   CAT a b      a; b                ALT a b     split L; a; jump E; L: b; E:
 *   REPEAT{m,n}  a (m times); then (split E; a) n-m times or, without a limit,
 *                L: split E; a; jump L; E: */
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "regex_impl.h"

struct parser {
    const char *s, *start;
    int flags, ere, error, depth, open_groups;
    int nodes_size, sets_size;
    unsigned closed;                    /* groups 1..9 that \N may refer to */
    struct compiled *re;
};

static int fail(struct parser *p, int error)
{
    if (!p->error) p->error = error;
    return -1;
}

/* Grows an array of the compiled expression by one element. */
static void *grow(struct parser *p, void *array, int count, int *size, size_t each)
{
    if (count < *size) return array;
    if (count >= 1 << 20) return fail(p, REG_ESPACE), NULL;
    int want = *size ? *size * 2 : 16;
    void *new = reallocarray(array, (size_t)want, each);
    if (!new) return fail(p, REG_ESPACE), NULL;
    *size = want;
    return new;
}
static int new_node(struct parser *p, int type, int value)
{
    struct node *v = grow(p, p->re->nodes, p->re->nnodes, &p->nodes_size, sizeof(*v));
    if (!v) return -1;
    p->re->nodes = v;
    v[p->re->nnodes] = (struct node){ .type = (unsigned char)type, .child = -1, .next = -1, .len = 1,
                                      .value = value };
    return p->re->nnodes++;
}
static struct set *new_set(struct parser *p)
{
    struct set *v = grow(p, p->re->sets, p->re->nsets, &p->sets_size, sizeof(*v));
    if (!v) return NULL;
    p->re->sets = v;
    memset(&v[p->re->nsets], 0, sizeof(*v));
    return &v[p->re->nsets++];
}

/* --- Bracket expressions ------------------------------------------------- */
int __regex_is_word(uint32_t c) { return c == '_' || iswalnum((wint_t)c); }

static int in_set(const struct set *set, uint32_t c)
{
    for (int i = 0; i < set->nranges; i++)
        if (set->ranges[i].from <= c && c <= set->ranges[i].to) return 1;
    for (int i = 0; i < set->nclasses; i++)
        if (iswctype((wint_t)c, set->classes[i])) return 1;
    return 0;
}
int __regex_in_set(const struct set *set, uint32_t c, int icase)
{
    if (c < 128) return set->ascii[c / 32] >> c % 32 & 1;
    int found = in_set(set, c);
    if (!found && icase) found = in_set(set, (uint32_t)towlower((wint_t)c)) || in_set(set, (uint32_t)towupper((wint_t)c));
    return found != set->negate;
}
/* Prepares the answers for ASCII. */
static void finish_set(struct parser *p, struct set *set)
{
    for (uint32_t c = 0; c < 128; c++) {
        int found = in_set(set, c);
        if (!found && p->flags & REG_ICASE)
            found = in_set(set, (uint32_t)tolower((int)c)) || in_set(set, (uint32_t)toupper((int)c));
        if (c == '\n' && set->negate && p->flags & REG_NEWLINE) found = 1;
        if (found != set->negate) set->ascii[c / 32] |= 1u << c % 32;
    }
}
static int add_range(struct parser *p, struct set *set, uint32_t from, uint32_t to)
{
    if (!(set->nranges & 7)) {
        struct range *r = reallocarray(set->ranges, (size_t)set->nranges + 8, sizeof(*r));
        if (!r) return fail(p, REG_ESPACE);
        set->ranges = r;
    }
    set->ranges[set->nranges++] = (struct range){ from, to };
    return 0;
}
/* One end of a range: a character, "[.x.]" or "[=x=]". */
static int set_item(struct parser *p, uint32_t *c)
{
    int n;
    if (*p->s == '[' && (p->s[1] == '.' || p->s[1] == '=')) {
        char kind = p->s[1];
        p->s += 2;
        *c = next_char(p->s, &n);
        if (!*c) return fail(p, REG_EBRACK);
        p->s += n;
        if (*p->s != kind || p->s[1] != ']') return fail(p, REG_ECOLLATE);
        p->s += 2;
        return 0;
    }
    *c = next_char(p->s, &n);
    if (!*c) return fail(p, REG_EBRACK);
    p->s += n;
    return 0;
}
static int parse_set(struct parser *p)
{
    struct set *set = new_set(p);
    if (!set) return -1;
    int index = p->re->nsets - 1;
    if (*p->s == '^') set->negate = 1, p->s++;
    const char *first = p->s;
    while (*p->s != ']' || p->s == first) {
        if (!*p->s) return fail(p, REG_EBRACK);
        if (*p->s == '[' && p->s[1] == ':') {
            const char *end = strstr(p->s + 2, ":]");
            char name[16];
            if (!end) return fail(p, REG_EBRACK);
            size_t n = (size_t)(end - p->s - 2);
            if (n >= sizeof(name)) return fail(p, REG_ECTYPE);
            memcpy(name, p->s + 2, n);
            name[n] = 0;
            wctype_t type = wctype(name);
            if (!type) return fail(p, REG_ECTYPE);
            if (p->flags & REG_ICASE && (!strcmp(name, "upper") || !strcmp(name, "lower"))) type = wctype("alpha");
            int known = 0;
            for (int i = 0; i < set->nclasses; i++) known |= set->classes[i] == type;
            if (!known) set->classes[set->nclasses++] = type;   /* there are 12 */
            p->s = end + 2;
            continue;
        }
        uint32_t from, to;
        if (set_item(p, &from)) return -1;
        to = from;
        if (*p->s == '-' && p->s[1] != ']') {
            p->s++;
            if (set_item(p, &to)) return -1;
            if (from > to) return fail(p, REG_ERANGE);
        }
        if (add_range(p, set, from, to)) return -1;
    }
    p->s++;
    finish_set(p, set);
    return new_node(p, SET, index);
}
/* \w \W \s \S */
static int class_node(struct parser *p, const char *name, int word, int negate)
{
    struct set *set = new_set(p);
    if (!set) return -1;
    set->classes[set->nclasses++] = wctype(name);
    if (word && add_range(p, set, '_', '_')) return -1;
    set->negate = negate;
    finish_set(p, set);
    return new_node(p, SET, p->re->nsets - 1);
}

/* --- Expressions --------------------------------------------------------- */
static int parse_alternatives(struct parser *p);

static int size_of(struct parser *p, int n)
{
    struct node *v = p->re->nodes, *node = &v[n];
    long long len = 0;
    int count = 0;
    for (int c = node->child; c >= 0; c = v[c].next) {
        len += v[c].len;
        node->has_group |= v[c].has_group;
        count++;
    }
    if (node->type == ALT) len += 2 * (count - 1);
    if (node->type == GROUP) node->has_group = 1, len += 2;
    if (node->type == REPEAT) {
        long long once = len;
        len = once * node->min + (node->max < 0 ? once + 4 : (once + 1) * (node->max - node->min));
        /* an empty body or {0} still takes one instruction */
        if (!len) len = 1;
    }
    if (len > MAX_PROGRAM) return fail(p, REG_ESPACE);
    node->len = (int)len;
    return n;
}

/* "{m,n}" after the brace. */
static int parse_bounds(struct parser *p, int *min, int *max)
{
    int v[2] = { -1, -1 }, comma = 0;
    for (int i = 0; i < 2; i++) {
        if (isdigit((unsigned char)*p->s)) {
            for (v[i] = 0; isdigit((unsigned char)*p->s); p->s++)
                if ((v[i] = v[i] * 10 + *p->s - '0') > RE_DUP_MAX) return fail(p, REG_BADBR);
        }
        if (i || *p->s != ',') break;
        comma = 1;
        p->s++;
    }
    if (!*p->s) return fail(p, REG_EBRACE);
    if (!p->ere && *p->s++ != '\\') return fail(p, REG_BADBR);
    if (*p->s++ != '}') return fail(p, REG_BADBR);
    if (v[0] < 0) {
        if (!comma || v[1] < 0) return fail(p, REG_BADBR);
        v[0] = 0;                       /* "{,n}" */
    }
    *min = v[0];
    *max = comma ? v[1] : v[0];
    return *max >= 0 && *max < *min ? fail(p, REG_BADBR) : 0;
}

static int parse_group(struct parser *p)
{
    int number = ++p->re->groups;
    if (++p->depth > MAX_DEPTH) return fail(p, REG_ESPACE);
    p->open_groups++;
    int inner = parse_alternatives(p);
    if (inner < 0) return -1;
    if (p->ere ? *p->s != ')' : *p->s != '\\') return fail(p, REG_EPAREN);
    p->s += p->ere ? 1 : 2;             /* parse_branch() stopped at "\)" */
    p->open_groups--;
    p->depth--;
    if (number < 10) p->closed |= 1u << number;
    int n = new_node(p, GROUP, number);
    if (n < 0) return -1;
    p->re->nodes[n].child = inner;
    return size_of(p, n);
}
static int parse_literal(struct parser *p)
{
    int len;
    uint32_t c = next_char(p->s, &len);
    p->s += len;
    if (p->flags & REG_ICASE) c = (uint32_t)towlower((wint_t)c);
    return new_node(p, CHAR, (int)c);
}
static int parse_escape(struct parser *p)
{
    char c = p->s[1];
    if (!c) return fail(p, REG_EESCAPE);
    p->s += 2;
    switch (c) {
    case '<': return new_node(p, ASSERTION, WORD_START);
    case '>': return new_node(p, ASSERTION, WORD_END);
    case 'b': return new_node(p, ASSERTION, WORD_EDGE);
    case 'B': return new_node(p, ASSERTION, NOT_WORD_EDGE);
    case '`': return new_node(p, ASSERTION, TEXT_START);
    case '\'': return new_node(p, ASSERTION, TEXT_END);
    case 'w': return class_node(p, "alnum", 1, 0);
    case 'W': return class_node(p, "alnum", 1, 1);
    case 's': return class_node(p, "space", 0, 0);
    case 'S': return class_node(p, "space", 0, 1);
    }
    if (c >= '1' && c <= '9') {
        if (!(p->closed >> (c - '0') & 1)) return fail(p, REG_ESUBREG);
        p->re->has_backref = 1;
        return new_node(p, BACKREF, c - '0');
    }
    p->s--;
    return parse_literal(p);
}

/* At the end of a branch? */
static int branch_ends(struct parser *p)
{
    const char *s = p->s;
    if (!*s) return 1;
    if (p->ere) return *s == '|' || (*s == ')' && p->open_groups);
    return *s == '\\' && (s[1] == '|' || (s[1] == ')' && p->open_groups));
}
static int parse_branch(struct parser *p)
{
    int list = new_node(p, CAT, 0), last = -1, begin = 1;
    if (list < 0) return -1;
    while (!branch_ends(p)) {
        const char *s = p->s;
        int atom, ere = p->ere, repeatable = 1;
        if (*s == '[') {
            p->s++;
            atom = parse_set(p);
        } else if (*s == '.') {
            p->s++;
            atom = new_node(p, ANY, 0);
        } else if (*s == '^' && (ere || begin)) {
            p->s++;
            atom = new_node(p, ASSERTION, BOL);
            repeatable = 0;
        } else if (*s == '$' && (ere || !s[1] || (s[1] == '\\' && (s[2] == '|' || (s[2] == ')' && p->open_groups))))) {
            p->s++;
            atom = new_node(p, ASSERTION, EOL);
            repeatable = 0;
        } else if (ere && *s == '(') {
            p->s++;
            atom = parse_group(p);
        } else if (ere && *s == ')') {
            return fail(p, REG_EPAREN);
        } else if (ere && (*s == '*' || *s == '+' || *s == '?' || *s == '{')) {
            return fail(p, REG_BADRPT);
        } else if (*s == '\\' && !ere && s[1] == '(') {
            p->s += 2;
            atom = parse_group(p);
        } else if (*s == '\\' && !ere && s[1] == ')') {
            return fail(p, REG_EPAREN);
        } else if (*s == '\\' && !ere && s[1] == '{') {
            return fail(p, REG_BADRPT);
        } else if (*s == '\\') {
            atom = parse_escape(p);
        } else {
            atom = parse_literal(p);    /* also "*" at the start of a basic one */
        }
        if (atom < 0) return -1;
        begin = 0;
        for (;;) {                      /* any number of repetition operators */
            int min = 0, max = -1;
            s = p->s;
            if (!repeatable && !ere) break;
            if (*s == '*') p->s++;
            else if (ere ? *s == '+' : *s == '\\' && s[1] == '+') min = 1, p->s += ere ? 1 : 2;
            else if (ere ? *s == '?' : *s == '\\' && s[1] == '?') max = 1, p->s += ere ? 1 : 2;
            else if (ere ? *s == '{' : *s == '\\' && s[1] == '{') {
                p->s += ere ? 1 : 2;
                if (parse_bounds(p, &min, &max)) return -1;
            } else break;
            if (!repeatable) return fail(p, REG_BADRPT);
            int r = new_node(p, REPEAT, 0);
            if (r < 0) return -1;
            struct node *v = p->re->nodes;
            v[r].child = atom, v[r].min = min, v[r].max = max;
            if ((atom = size_of(p, r)) < 0) return -1;
        }
        if (last < 0) p->re->nodes[list].child = atom;
        else p->re->nodes[last].next = atom;
        last = atom;
    }
    if (last < 0) {
        p->re->nodes[list].type = EMPTY;
        return list;
    }
    return size_of(p, list);
}
static int parse_alternatives(struct parser *p)
{
    int first = parse_branch(p), last = first, list = -1;
    while (last >= 0 && (p->ere ? *p->s == '|' : *p->s == '\\' && p->s[1] == '|')) {
        p->s += p->ere ? 1 : 2;
        if (list < 0) {
            if ((list = new_node(p, ALT, 0)) < 0) return -1;
            p->re->nodes[list].child = first;
        }
        int next = parse_branch(p);
        if (next < 0) return -1;
        p->re->nodes[last].next = next;
        last = next;
    }
    if (last < 0 || list < 0) return last;
    return size_of(p, list);
}

/* --- Code ---------------------------------------------------------------- */
static void emit(struct compiled *re, int n, int pc)
{
    const struct node *v = re->nodes, *node = &v[n];
    struct inst *code = re->insts;
    int end = pc + node->len;
#define PUT(o, value) (code[pc].op = (o), code[pc++].x = (value))
    switch (node->type) {
    case EMPTY: PUT(OP_NOP, 0); break;
    case CHAR: PUT(OP_CHAR, node->value); break;
    case ANY: PUT(OP_ANY, 0); break;
    case SET: PUT(OP_SET, node->value); break;
    case ASSERTION: PUT(OP_ASSERT, node->value); break;
    case BACKREF: PUT(OP_BACKREF, node->value); break;
    case GROUP:
        PUT(OP_SAVE, node->value * 2);
        emit(re, node->child, pc);
        pc = end - 1;
        PUT(OP_SAVE, node->value * 2 + 1);
        break;
    case CAT:
        for (int c = node->child; c >= 0; c = v[c].next) emit(re, c, pc), pc += v[c].len;
        break;
    case ALT:
        for (int c = node->child; c >= 0; c = v[c].next) {
            int after = pc + v[c].len + 2;
            if (v[c].next >= 0) PUT(OP_SPLIT, after);
            emit(re, c, pc);
            pc += v[c].len;
            if (v[c].next >= 0) PUT(OP_JUMP, end);
        }
        break;
    case REPEAT: {
        int once = v[node->child].len;
        for (int i = 0; i < node->min; i++) emit(re, node->child, pc), pc += once;
        if (node->max < 0) {
            int top = pc, slot = re->nslots++;
            PUT(OP_SPLIT, end);
            code[pc].slot = (short)slot;
            PUT(OP_MARK, 0);            /* back references: remembers the position ... */
            emit(re, node->child, pc);
            pc += once;
            code[pc].slot = (short)slot;
            PUT(OP_LOOP, end);          /* ... and leaves the loop if nothing was matched */
            PUT(OP_JUMP, top);
        }
        for (int i = node->min; i < node->max; i++) {
            PUT(OP_SPLIT, end);
            emit(re, node->child, pc);
            pc += once;
        }
        if (pc < end) PUT(OP_NOP, 0);
        break;
    }
    }
}

/* Collects the bytes that a match can start with; gives up (use_first = 0) if
 * the expression can match the empty string. */
static void find_first(struct compiled *re)
{
    int *stack = malloc((size_t)(re->ninsts + 1) * 2 * sizeof(int)), n = 0;
    unsigned char *seen = calloc((size_t)re->ninsts + 1, 1);
    if (!stack || !seen) goto out;
    stack[n++] = 0;
    while (n) {
        int pc = stack[--n];
        if (seen[pc]) continue;
        seen[pc] = 1;
        const struct inst *i = &re->insts[pc];
        switch (i->op) {
        case OP_CHAR: {
            char buf[4];
            uint32_t c = (uint32_t)i->x;
            int len = 0;
            if (c < 0xdc80 || c > 0xdcff) len = __utf8_encode(buf, c);
            /* The other case of a letter can have another first byte, even
             * another length: allow all bytes >= 128 then. */
            if (!len) re->first[c & 255] = 1;
            else if (c < 128) {
                re->first[c] = 1;
                if (re->flags & REG_ICASE) {
                    re->first[toupper((int)c)] = 1;
                    memset(re->first + 128, 1, 128);
                }
            } else if (re->flags & REG_ICASE) memset(re->first, 1, 256);
            else re->first[(unsigned char)buf[0]] = 1;
            break;
        }
        case OP_SET:
            for (uint32_t c = 1; c < 128; c++)
                if (__regex_in_set(&re->sets[i->x], c, 0)) re->first[c] = 1;
            memset(re->first + 128, 1, 128);
            break;
        case OP_ANY: memset(re->first + 1, 1, 255); break;
        case OP_SPLIT: stack[n++] = i->x, stack[n++] = pc + 1; break;
        case OP_JUMP: stack[n++] = i->x; break;
        case OP_BACKREF: case OP_END: goto out;
        case OP_LOOP: stack[n++] = i->x, stack[n++] = pc + 1; break;
        default: stack[n++] = pc + 1; break;
        }
    }
    re->use_first = 1;
    int count = 0;
    for (int c = 0; c < 256; c++) if (re->first[c]) re->only_byte = c, count++;
    if (count != 1) re->only_byte = -1;
out:
    free(stack);
    free(seen);
}

void regfree(regex_t *preg)
{
    struct compiled *re = preg->__opaque;
    if (!re) return;
    for (int i = 0; i < re->nsets; i++) free(re->sets[i].ranges);
    free(re->sets);
    free(re->nodes);
    free(re->insts);
    free(re);
    preg->__opaque = NULL;
}

int regcomp(regex_t *restrict preg, const char *restrict pattern, int flags)
{
    struct compiled *re = calloc(1, sizeof(*re));
    preg->__opaque = re;
    if (!re) return REG_ESPACE;
    struct parser p = { .s = pattern, .start = pattern, .flags = flags, .ere = !!(flags & REG_EXTENDED), .re = re };
    re->flags = flags;
    re->root = parse_alternatives(&p);
    if (!p.error && *p.s) p.error = REG_EPAREN;
    if (!p.error) {
        re->ninsts = re->nodes[re->root].len;
        /* Slots: two per group, then one per loop. */
        re->nslots = 2 * (re->groups + 1);
        re->insts = calloc((size_t)re->ninsts + 1, sizeof(*re->insts));
        if (!re->insts) p.error = REG_ESPACE;
    }
    if (p.error) {
        regfree(preg);
        return p.error;
    }
    emit(re, re->root, 0);
    re->insts[re->ninsts].op = OP_END;
    find_first(re);
    preg->re_nsub = (size_t)re->groups;
    return 0;
}

size_t regerror(int code, const regex_t *restrict re, char *restrict buf, size_t size)
{
    static const char *const text[] = {
        "Success", "No match", "Invalid regular expression", "Invalid collation character",
        "Invalid character class name", "Trailing backslash", "Invalid back reference",
        "Unmatched [", "Unmatched ( or )", "Unmatched {", "Invalid contents of {}", "Invalid range end",
        "Expression too large or out of memory", "Repetition without a preceding expression",
    };
    (void)re;
    const char *s = code >= 0 && code < (int)countof(text) ? text[code] : "Unknown error";
    return strlcpy(buf ? buf : (char[1]){ 0 }, s, buf ? size : 0) + 1;
}
