/* $(( )): 64-bit integer expressions with C operators. */
#include "sh.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

struct arith {
    const char *s;
    const char *error;
    int skip;                   /* > 0: in an unused branch, no side effects */
    int depth;
};

static long long expression(struct arith *a, int level);

static void blanks(struct arith *a)
{
    while (isspace((unsigned char)*a->s)) a->s++;
}

static bool accept(struct arith *a, const char *op)
{
    size_t n = strlen(op);
    blanks(a);
    if (strncmp(a->s, op, n)) return false;
    a->s += n;
    return true;
}

static long long parse_number(struct arith *a, const char **sp)
{
    char *end;
    errno = 0;
    long long v = (long long)strtoull(*sp, &end, 0);
    if (errno || is_name_char(*end)) a->error = "bad number";
    *sp = end;
    return v;
}

static long long variable(struct arith *a, const char *name)
{
    const char *s = var_get(name);
    if (!s) {
        if (sh.opt_u && !a->skip) a->error = "parameter not set";
        return 0;
    }
    while (isspace((unsigned char)*s)) s++;
    if (!*s) return 0;
    /* The value may be an expression again: x=y+1. */
    if (++a->depth > 64) {
        a->error = "expression nested too deeply";
        return 0;
    }
    struct arith inner = {.s = s, .skip = a->skip, .depth = a->depth};
    long long v = expression(&inner, 0);
    blanks(&inner);
    if (inner.error || *inner.s) a->error = inner.error ? inner.error : "bad number";
    a->depth--;
    return v;
}

static void assign(struct arith *a, const char *name, long long v)
{
    char text[32];
    if (a->skip || a->error) return;
    snprintf(text, sizeof(text), "%lld", v);
    if (!var_set(name, text, 0)) a->error = "assignment to a read-only variable";
}

static long long wrap_add(long long a, long long b) { return (long long)((unsigned long long)a + (unsigned long long)b); }
static long long wrap_sub(long long a, long long b) { return (long long)((unsigned long long)a - (unsigned long long)b); }

static long long apply(struct arith *a, const char *op, long long x, long long y)
{
    switch (op[0]) {
    case '*': return (long long)((unsigned long long)x * (unsigned long long)y);
    case '/': case '%':
        if (!y) {
            if (!a->skip) a->error = "division by zero";
            return 0;
        }
        if (y == -1) return op[0] == '/' ? wrap_sub(0, x) : 0;  /* LLONG_MIN / -1 traps */
        return op[0] == '/' ? x / y : x % y;
    case '+': return wrap_add(x, y);
    case '-': return wrap_sub(x, y);
    case '<':
        if (op[1] == '<') return (long long)((unsigned long long)x << (y & 63));
        return op[1] == '=' ? x <= y : x < y;
    case '>':
        if (op[1] == '>') return x >> (y & 63);
        return op[1] == '=' ? x >= y : x > y;
    case '=': return x == y;
    case '!': return x != y;
    case '&': return x & y;
    case '^': return x ^ y;
    case '|': return x | y;
    }
    return 0;
}

static long long primary(struct arith *a)
{
    blanks(a);
    if (a->depth > 200) {
        a->error = "expression nested too deeply";
        return 0;
    }
    a->depth++;
    long long v = 0;
    if (accept(a, "(")) {
        v = expression(a, 0);
        if (!a->error && !accept(a, ")")) a->error = "missing )";
    } else if (!strncmp(a->s, "++", 2) || !strncmp(a->s, "--", 2)) {
        int delta = *a->s == '+' ? 1 : -1;
        const char *p = a->s + 2;
        while (isspace((unsigned char)*p)) p++;
        size_t n = name_length(p, p + strlen(p));
        if (n) {
            char *name = cmd_strndup(p, n);
            a->s = p + n;
            v = wrap_add(variable(a, name), delta);
            assign(a, name, v);
            free(name);
        } else {                                        /* - -5 */
            a->s += 2;
            v = primary(a);
        }
    } else if (accept(a, "!")) v = !primary(a);
    else if (accept(a, "~")) v = ~primary(a);
    else if (accept(a, "-")) v = wrap_sub(0, primary(a));
    else if (accept(a, "+")) v = primary(a);
    else if (isdigit((unsigned char)*a->s)) v = parse_number(a, &a->s);
    else if (is_name_start(*a->s)) {
        static const char *const ops[] = {"<<=", ">>=", "*=", "/=", "%=", "+=", "-=", "&=", "^=", "|="};
        size_t n = name_length(a->s, a->s + strlen(a->s));
        char *name = cmd_strndup(a->s, n);
        a->s += n;
        blanks(a);
        bool done = false;
        if (a->s[0] == '=' && a->s[1] != '=') {
            a->s++;
            v = expression(a, 1);
            assign(a, name, v);
            done = true;
        }
        for (size_t i = 0; !done && i < CMD_COUNT(ops); i++) {
            if (!accept(a, ops[i])) continue;
            long long right = expression(a, 1);
            v = apply(a, ops[i], variable(a, name), right);
            assign(a, name, v);
            done = true;
        }
        if (!done) {
            v = variable(a, name);
            if (accept(a, "++")) assign(a, name, wrap_add(v, 1));
            else if (accept(a, "--")) assign(a, name, wrap_sub(v, 1));
        }
        free(name);
    } else {
        a->error = *a->s ? "syntax error in expression" : "expression expected";
    }
    a->depth--;
    return v;
}

/* The binary operator at the cursor, with its precedence. */
static const char *operator_at(struct arith *a, int *precedence)
{
    static const struct { const char *op; int precedence; } table[] = {
        {"||", 3}, {"&&", 4}, {"==", 8}, {"!=", 8}, {"<<", 10}, {">>", 10}, {"<=", 9}, {">=", 9},
        {"<", 9}, {">", 9}, {"|", 5}, {"^", 6}, {"&", 7}, {"+", 11}, {"-", 11}, {"*", 12},
        {"/", 12}, {"%", 12},
    };
    blanks(a);
    for (size_t i = 0; i < CMD_COUNT(table); i++)
        if (!strncmp(a->s, table[i].op, strlen(table[i].op))) {
            *precedence = table[i].precedence;
            return table[i].op;
        }
    return NULL;
}

/* level 0: comma; 1: assignment and ?:; above: binary operators. */
static long long expression(struct arith *a, int level)
{
    if (level == 0) {
        long long v = expression(a, 1);
        while (!a->error && accept(a, ",")) v = expression(a, 1);
        return v;
    }
    long long v = primary(a);
    int precedence;
    const char *op;
    while (!a->error && (op = operator_at(a, &precedence)) && precedence >= (level < 3 ? 3 : level)) {
        a->s += strlen(op);
        bool lazy = precedence <= 4 && (precedence == 3 ? v != 0 : v == 0);
        a->skip += lazy;
        long long right = expression(a, precedence + 1);
        a->skip -= lazy;
        if (precedence == 3) v = v || right;
        else if (precedence == 4) v = v && right;
        else v = apply(a, op, v, right);
    }
    if (level == 1 && !a->error && accept(a, "?")) {
        bool yes = v != 0;
        a->skip += !yes;
        long long x = expression(a, 0);
        a->skip -= !yes;
        if (!a->error && !accept(a, ":")) a->error = "missing :";
        a->skip += yes;
        long long y = a->error ? 0 : expression(a, 1);
        a->skip -= yes;
        v = yes ? x : y;
    }
    return v;
}

bool arith_eval(const char *text, long long *result)
{
    struct arith a = {.s = text};
    blanks(&a);
    *result = *a.s ? expression(&a, 0) : 0;
    blanks(&a);
    if (!a.error && *a.s) a.error = "syntax error in expression";
    if (!a.error) return true;
    sh_fail(2, "arithmetic expression: %s: \"%s\"", a.error, text);
    return false;
}
