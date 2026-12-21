/* Mount options and /System/Config/fstab, for mount(1) and init. */
#include <cmd.h>
#include <minios.h>
#include <string.h>

static const struct { const char *name; uint32_t set, clear; } names[] = {
    {"ro", MS_RDONLY, 0}, {"rw", 0, MS_RDONLY}, {"nosuid", MS_NOSUID, 0}, {"suid", 0, MS_NOSUID},
    {"nodev", MS_NODEV, 0}, {"dev", 0, MS_NODEV}, {"noexec", MS_NOEXEC, 0}, {"exec", 0, MS_NOEXEC},
    {"remount", MS_REMOUNT, 0}, {"bind", MS_BIND, 0}, {"defaults", 0, 0}, {"auto", 0, 0}, {"noauto", 0, 0},
};

void cmd_mount_options(const char *text, uint32_t *flags, struct cbuf *rest)
{
    while (*text) {
        size_t n = strcspn(text, ","), i = 0;
        while (i < CMD_COUNT(names) && (strlen(names[i].name) != n || memcmp(names[i].name, text, n))) i++;
        if (i < CMD_COUNT(names)) *flags = (*flags & ~names[i].clear) | names[i].set;
        else if (n) {
            if (rest->n) cbuf_putc(rest, ',');
            cbuf_add(rest, text, n);
        }
        text += n + (text[n] == ',');
    }
}

bool cmd_fstab_next(FILE *f, struct cmd_fstab *e)
{
    struct cbuf line = {0};
    bool found = false;
    while (!found && cmd_getline(f, &line, NULL)) {
        memset(e, 0, sizeof(*e));
        int n = sscanf(line.s, "%127s %127s %31s %127s", e->source, e->target, e->fstype, e->options);
        found = n >= 3 && e->source[0] != '#' && e->target[0] == '/';
    }
    cbuf_free(&line);
    return found;
}
