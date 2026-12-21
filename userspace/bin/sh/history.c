/* Command history, kept in ~/.sh_history (one entry per line; line breaks
 * inside an entry and backslashes are escaped). */
#include "sh.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { KEEP = 1000 };
static char *entries[KEEP];
static int count;
static char *file;

int history_count(void) { return count; }
const char *history_get(int index) { return index >= 0 && index < count ? entries[index] : NULL; }

static void append(char *text)
{
    if (count == KEEP) {
        free(entries[0]);
        memmove(entries, entries + 1, (KEEP - 1) * sizeof(*entries));
        count--;
    }
    entries[count++] = text;
}

static void write_entry(struct cbuf *out, const char *s)
{
    for (; *s; s++) {
        if (*s == '\n') cbuf_str(out, "\\n");
        else if (*s == '\\') cbuf_str(out, "\\\\");
        else cbuf_putc(out, *s);
    }
    cbuf_putc(out, '\n');
}

void history_load(void)
{
    const char *home = var_get("HOME"), *given = var_get("HISTFILE");
    if (given) file = *given ? cmd_strdup(given) : NULL;
    else if (home && *home) file = cmd_join(home, ".sh_history");
    FILE *f = file ? fopen(file, "re") : NULL;
    struct cbuf line = {0};
    int lines = 0;
    if (!f) return;
    for (; cmd_getline(f, &line, NULL); lines++) {
        char *out = line.s;
        for (const char *s = line.s; *s; s++) {
            if (*s == '\\' && s[1]) *out++ = *++s == 'n' ? '\n' : *s;
            else *out++ = *s;
        }
        *out = 0;
        if (*line.s) append(cmd_strdup(line.s));
    }
    cbuf_free(&line);
    fclose(f);
    if (lines <= 2 * KEEP) return;
    /* The file only grows while shells run; shorten it at a quiet moment. */
    struct cbuf text = {0};
    for (int i = 0; i < count; i++) write_entry(&text, entries[i]);
    char *temp = cmd_strndup(file, strlen(file) + 4);
    strcat(temp, ".new");
    int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd >= 0) {
        bool ok = cmd_write_all(fd, text.s, text.n);
        close(fd);
        if (!ok || rename(temp, file)) unlink(temp);
    }
    free(temp);
    cbuf_free(&text);
}

void history_add(const char *text, size_t n)
{
    while (n && (text[n - 1] == '\n' || text[n - 1] == ' ')) n--;
    /* A leading space keeps a command (say, with a password) out. */
    if (!n || *text == ' ') return;
    if (count && strlen(entries[count - 1]) == n && !memcmp(entries[count - 1], text, n)) return;
    append(cmd_strndup(text, n));
    if (!file) return;
    struct cbuf line = {0};
    write_entry(&line, entries[count - 1]);
    int fd = open(file, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd >= 0) {
        cmd_write_all(fd, line.s, line.n);
        close(fd);
    }
    cbuf_free(&line);
}

int builtin_history(int argc, char **argv)
{
    long long n = count;
    if (argc > 1 && !strcmp(argv[1], "-c")) {
        while (count) free(entries[--count]);
        if (file && truncate(file, 0) && errno != ENOENT) return sh_error("history: %s: %s", file, strerror(errno)), 1;
        return 0;
    }
    if (argc > 1 && !cmd_number(argv[1], 0, KEEP, &n)) return sh_error("usage: history [-c | count]"), 2;
    for (int i = n > count ? 0 : count - (int)n; i < count; i++) printf("%5d  %s\n", i + 1, entries[i]);
    return 0;
}
