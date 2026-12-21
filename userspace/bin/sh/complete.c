/* Tab completion: commands, files, variables, users. */
#include "sh.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct candidate *found;
static int found_count;
static char quote;              /* the word starts with this quote, or 0 */
static bool ends;               /* a unique result is complete: add a blank */

static void add(const char *head, const char *text, const char *label, char suffix)
{
    struct cbuf b = {0};
    cbuf_str(&b, head);                 /* as typed, already quoted */
    for (const char *s = text; *s; s++) {
        if (quote == '\'' && *s == '\'') cbuf_str(&b, "'\\'");
        else if (quote == '"' ? strchr("\"\\$`", *s) != NULL
                              : !quote && strchr(" \t\n\"'\\$`&|;<>()*?[]#!{}", *s) != NULL) cbuf_putc(&b, '\\');
        cbuf_putc(&b, *s);
    }
    if (suffix) cbuf_putc(&b, suffix);
    found = cmd_realloc(found, (found_count + 1) * sizeof(*found));
    struct cbuf shown = {0};
    cbuf_printf(&shown, "%s%s", label, suffix ? "/" : "");
    found[found_count++] = (struct candidate){b.s, shown.s};
}

static int by_text(const void *a, const void *b)
{
    return strcmp(((const struct candidate *)a)->text, ((const struct candidate *)b)->text);
}

static void add_plain(const char *name)
{
    add("", name, name, 0);
}

static void commands(const char *prefix)
{
    size_t n = strlen(prefix);
    static const char *const words[] = {"if", "then", "else", "elif", "for", "while", "until", "do", "done", "case"};
    for (size_t i = 0; i < CMD_COUNT(words); i++)
        if (n > 1 && !strncmp(words[i], prefix, n)) add_plain(words[i]);
    for (const struct builtin *b = builtins; b->name; b++)
        if (!strncmp(b->name, prefix, n)) add_plain(b->name);
    for (struct function *f = functions; f; f = f->next)
        if (!strncmp(f->name, prefix, n)) add_plain(f->name);
    for (struct alias *a = aliases; a; a = a->next)
        if (!strncmp(a->name, prefix, n)) add_plain(a->name);
    const char *path = var_get("PATH");
    for (const char *p = path ? path : ""; *p;) {
        size_t len = strcspn(p, ":");
        char *dir = len ? cmd_strndup(p, len) : cmd_strdup(".");
        DIR *d = opendir(dir);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] == '.' || strncmp(e->d_name, prefix, n)) continue;
            char *full = cmd_join(dir, e->d_name);
            if (!access(full, X_OK) && !cmd_is_dir(full)) add_plain(e->d_name);
            free(full);
        }
        if (d) closedir(d);
        free(dir);
        p += len + (p[len] == ':');
    }
}

/* `typed` is the word as written, `word` the same without quotes. */
static void files(const char *typed, const char *word, bool directories, bool programs)
{
    const char *slash = strrchr(word, '/'), *base = slash ? slash + 1 : word;
    const char *typed_slash = strrchr(typed, '/');
    char *head = cmd_strndup(typed, typed_slash ? typed_slash + 1 - typed : quote ? 1 : 0);
    char *dir = cmd_strndup(word, slash ? slash + 1 - word : 0), *home = NULL;
    if (*dir == '~' && !quote) {
        size_t n = strcspn(dir, "/");
        home = home_of(dir + 1, n - 1);
        if (home) {
            char *full = cmd_join(home, dir + n + 1);
            free(dir);
            dir = full;
        }
    }
    DIR *d = opendir(*dir ? dir : ".");
    struct dirent *e;
    size_t n = strlen(base);
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.' && *base != '.') continue;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || strncmp(e->d_name, base, n)) continue;
        char *full = cmd_join(*dir ? dir : ".", e->d_name);
        bool is_dir = cmd_is_dir(full);
        if (is_dir || (!directories && (!programs || !access(full, X_OK)))) add(head, e->d_name, e->d_name, is_dir ? '/' : 0);
        free(full);
    }
    if (d) closedir(d);
    free(head);
    free(dir);
    free(home);
}

static void add_variable(const char *name)
{
    struct cbuf b = {0};
    cbuf_printf(&b, "$%s", name);
    found = cmd_realloc(found, (found_count + 1) * sizeof(*found));
    found[found_count++] = (struct candidate){b.s, cmd_strdup(name)};
}

int complete_line(const char *line, size_t cursor, size_t *start, struct candidate **out)
{
    struct cbuf word = {0};
    char *first = NULL;                 /* command name of the current command */
    size_t begin = 0;
    bool command = true, in_quote = false;
    char active = 0;
    found = NULL;
    found_count = 0;
    quote = 0;
    cbuf_reset(&word);
    for (size_t i = 0; i < cursor; i++) {
        char c = line[i];
        if (active) {
            if (c == active) active = 0;
            else if (c == '\\' && active == '"' && i + 1 < cursor) cbuf_putc(&word, line[++i]);
            else cbuf_putc(&word, c);
        } else if (c == '\\' && i + 1 < cursor) {
            cbuf_putc(&word, line[++i]);
        } else if (c == '\'' || c == '"') {
            if (i == begin) quote = c;
            active = c;
        } else if (strchr(" \t\n;&|()<>", c)) {
            static const char *const before[] = {"if", "then", "else", "elif", "while", "until", "do", "!", "{",
                                                 "command", "exec", "nice", "su", "sudo"};
            if (word.n) {
                bool transparent = strchr(word.s, '=') && command;
                for (size_t k = 0; k < CMD_COUNT(before); k++) transparent |= !strcmp(word.s, before[k]);
                if (command && !transparent) {
                    free(first);
                    first = cmd_strdup(word.s);
                    command = false;
                }
            }
            if (strchr(";&|(\n", c)) command = true;
            else if (strchr("<>", c)) command = false;
            cbuf_reset(&word);
            quote = 0;
            begin = i + 1;
        } else {
            cbuf_putc(&word, c);
        }
    }
    in_quote = active;
    *start = begin;
    char *typed = cmd_strndup(line + begin, cursor - begin);
    const char *dollar = strrchr(typed, '$');
    ends = true;
    if (dollar && (!in_quote || active == '"') && dollar[1 + strspn(dollar + 1, "abcdefghijklmnopqrstuvwxyz"
                                   "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")] == 0) {
        *start = begin + (dollar - typed);
        var_complete(dollar + 1, add_variable);
        ends = false;
    } else if (*typed == '~' && !strchr(typed, '/')) {
        struct cmd_user u;
        FILE *f = cmd_config_open("passwd");
        while (f && cmd_user_next(f, &u))
            if (!strncmp(u.name, typed + 1, strlen(typed + 1))) add("~", u.name, u.name, '/');
        if (f) fclose(f);
    } else if (command && !strchr(word.s, '/')) {
        if (word.n) commands(word.s);
    } else {
        files(typed, word.s, first && (!strcmp(first, "cd") || !strcmp(first, "rmdir")), command);
    }
    free(first);
    free(typed);
    cbuf_free(&word);
    if (found_count) qsort(found, found_count, sizeof(*found), by_text);
    int n = 0;
    for (int i = 0; i < found_count; i++) {     /* the same name in two places */
        if (n && !strcmp(found[n - 1].text, found[i].text)) {
            free(found[i].text);
            free(found[i].label);
        } else {
            found[n++] = found[i];
        }
    }
    if (n == 1 && ends && found[0].text[strlen(found[0].text) - 1] != '/') {
        struct cbuf b = {0};
        cbuf_str(&b, found[0].text);
        if (quote) cbuf_putc(&b, quote);
        cbuf_putc(&b, ' ');
        free(found[0].text);
        found[0].text = b.s;
    }
    *out = found;
    return n;
}
