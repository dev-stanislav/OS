/* Variables, functions, aliases. */
#include "sh.h"
#include <stdlib.h>
#include <string.h>

enum { BUCKETS = 256 };
struct var {
    struct var *next;
    char *name;
    char *value;                /* NULL: declared (export x) but unset */
    unsigned flags;
};
static struct var *table[BUCKETS];
struct function *functions;
struct alias *aliases;

static struct var **find(const char *name, size_t n)
{
    unsigned h = 5381;
    for (size_t i = 0; i < n; i++) h = h * 33 + (unsigned char)name[i];
    struct var **p = &table[h % BUCKETS];
    while (*p && (strncmp((*p)->name, name, n) || (*p)->name[n])) p = &(*p)->next;
    return p;
}

const char *var_get_n(const char *name, size_t n)
{
    struct var *v = *find(name, n);
    return v ? v->value : NULL;
}

const char *var_get(const char *name)
{
    return var_get_n(name, strlen(name));
}

static struct var *obtain(const char *name, size_t n)
{
    struct var **p = find(name, n);
    if (!*p) {
        *p = cmd_alloc(sizeof(**p));
        (*p)->name = cmd_strndup(name, n);
    }
    return *p;
}

static bool set_n(const char *name, size_t n, const char *value, unsigned add_flags)
{
    struct var *v = obtain(name, n);
    if (value) {
        if (v->flags & V_READONLY) return false;
        char *copy = cmd_strdup(value);         /* value may be the old one */
        free(v->value);
        v->value = copy;
        if (sh.opt_a) add_flags |= V_EXPORT;
    }
    v->flags |= add_flags;
    return true;
}

bool var_set(const char *name, const char *value, unsigned add_flags)
{
    return set_n(name, strlen(name), value, add_flags);
}

bool var_assign(const char *text, unsigned add_flags)
{
    size_t n = strcspn(text, "=");
    return set_n(text, n, text[n] ? text + n + 1 : NULL, add_flags);
}

void var_flags(const char *name, unsigned add_flags)
{
    set_n(name, strlen(name), NULL, add_flags);
}

bool var_unset(const char *name)
{
    struct var **p = find(name, strlen(name)), *v = *p;
    if (!v) return true;
    if (v->flags & V_READONLY) return false;
    *p = v->next;
    free(v->name);
    free(v->value);
    free(v);
    return true;
}

char **var_environment(void)
{
    static char **env;
    for (char **e = env; e && *e; e++) free(*e);
    size_t n = 0, cap = 32;
    env = cmd_realloc(env, cap * sizeof(*env));
    for (int i = 0; i < BUCKETS; i++)
        for (struct var *v = table[i]; v; v = v->next) {
            if (!(v->flags & V_EXPORT) || !v->value) continue;
            struct cbuf b = {0};
            cbuf_printf(&b, "%s=%s", v->name, v->value);
            if (n + 1 == cap) env = cmd_realloc(env, (cap *= 2) * sizeof(*env));
            env[n++] = b.s;
        }
    env[n] = NULL;
    return env;
}

void var_import(char **env)
{
    for (; env && *env; env++) {
        size_t n = name_length(*env, *env + strlen(*env));
        if (n && (*env)[n] == '=') set_n(*env, n, *env + n + 1, V_EXPORT);
    }
}

void print_quoted(const char *s)
{
    putchar('\'');
    for (; *s; s++) {
        if (*s == '\'') fputs("'\\''", stdout);
        else putchar(*s);
    }
    putchar('\'');
}

static int by_name(const void *a, const void *b)
{
    return strcmp((*(struct var *const *)a)->name, (*(struct var *const *)b)->name);
}

/* With flags 0 prints all that have a value, else those with the flags. */
void var_print(unsigned flags, const char *prefix)
{
    struct var **list = NULL;
    size_t n = 0;
    for (int i = 0; i < BUCKETS; i++)
        for (struct var *v = table[i]; v; v = v->next)
            if (flags ? (v->flags & flags) == flags : v->value != NULL) {
                list = cmd_realloc(list, (n + 1) * sizeof(*list));
                list[n++] = v;
            }
    if (n) qsort(list, n, sizeof(*list), by_name);
    for (size_t i = 0; i < n; i++) {
        printf("%s%s", prefix, list[i]->name);
        if (list[i]->value) {
            putchar('=');
            print_quoted(list[i]->value);
        }
        putchar('\n');
    }
    free(list);
}

void var_complete(const char *prefix, void (*add)(const char *))
{
    size_t n = strlen(prefix);
    for (int i = 0; i < BUCKETS; i++)
        for (struct var *v = table[i]; v; v = v->next)
            if (v->value && !strncmp(v->name, prefix, n)) add(v->name);
}

/* --- temporary values: `local` and "x=1 command" ------------------------------- */
struct saved {
    char *name, *value;
    unsigned flags;
    bool existed;
};
static struct saved *saves;
static size_t save_count, save_cap;

size_t var_mark(void) { return save_count; }

void var_save(const char *name)
{
    struct var *v = *find(name, strlen(name));
    if (save_count == save_cap) saves = cmd_realloc(saves, (save_cap = save_cap ? save_cap * 2 : 8) * sizeof(*saves));
    saves[save_count++] = (struct saved){
        .name = cmd_strdup(name),
        .value = v && v->value ? cmd_strdup(v->value) : NULL,
        .flags = v ? v->flags : 0,
        .existed = v != NULL,
    };
}

void var_restore(size_t mark)
{
    while (save_count > mark) {
        struct saved *s = &saves[--save_count];
        struct var *v = obtain(s->name, strlen(s->name));
        free(v->value);
        v->value = s->value;
        v->flags = s->flags;
        if (!s->existed) var_unset(s->name);
        free(s->name);
    }
}

/* --- functions and aliases ------------------------------------------------------------ */
struct function *function_find(const char *name)
{
    for (struct function *f = functions; f; f = f->next)
        if (!strcmp(f->name, name)) return f;
    return NULL;
}

void function_define(const char *name, struct node *body, struct arena *arena)
{
    struct function *f = function_find(name);
    if (!f) {
        f = cmd_alloc(sizeof(*f));
        f->name = cmd_strdup(name);
        f->next = functions;
        functions = f;
    }
    arena->refs++;
    arena_unref(f->arena);
    f->body = body;
    f->arena = arena;
}

bool function_unset(const char *name)
{
    for (struct function **p = &functions, *f; (f = *p); p = &f->next)
        if (!strcmp(f->name, name)) {
            *p = f->next;
            arena_unref(f->arena);
            free(f->name);
            free(f);
            return true;
        }
    return false;
}

struct alias *alias_find(const char *name, size_t n)
{
    for (struct alias *a = aliases; a; a = a->next)
        if (!strncmp(a->name, name, n) && !a->name[n]) return a;
    return NULL;
}

void alias_set(const char *name, const char *value)
{
    struct alias *a = alias_find(name, strlen(name));
    if (!a) {
        struct alias **p = &aliases;            /* sorted for listings */
        while (*p && strcmp((*p)->name, name) < 0) p = &(*p)->next;
        a = cmd_alloc(sizeof(*a));
        a->name = cmd_strdup(name);
        a->next = *p;
        *p = a;
    }
    free(a->value);
    a->value = cmd_strdup(value);
}

bool alias_unset(const char *name)
{
    for (struct alias **p = &aliases, *a; (a = *p); p = &a->next)
        if (!strcmp(a->name, name)) {
            *p = a->next;
            free(a->name);
            free(a->value);
            free(a);
            return true;
        }
    return false;
}
