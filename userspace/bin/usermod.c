/* usermod - change a user. */
#include <cmd.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: usermod [options] NAME\n"
    "Change a user.\n\n"
    "  -c TEXT   full name             -s PATH   shell\n"
    "  -g GROUP  main group            -d PATH   home directory (-m moves the files)\n"
    "  -G A,B    exactly these other groups; with -a: these as well\n"
    "  -r GROUP  leave this group\n";

/* Whole names in a comma-separated list. */
static bool in_list(const char *list, const char *name)
{
    size_t n = strlen(name);
    for (const char *s = list; *s;) {
        size_t len = strcspn(s, ",");
        if (len == n && !memcmp(s, name, n)) return true;
        s += len + (s[len] == ',');
    }
    return false;
}

static void set_member(const struct cmd_group *g, const char *user, bool member)
{
    struct cbuf line = {0};
    if (cmd_member_of(g, user) == member) return;
    cbuf_printf(&line, "%s:x:%d:", g->name, (int)g->gid);
    bool first = true;
    for (const char *s = g->members; *s;) {
        size_t n = strcspn(s, ",");
        if (n && !(strlen(user) == n && !memcmp(s, user, n))) {
            if (!first) cbuf_putc(&line, ',');
            cbuf_add(&line, s, n);
            first = false;
        }
        s += n + (s[n] == ',');
    }
    if (member) cbuf_printf(&line, "%s%s", first ? "" : ",", user);
    if (!cmd_config_update("group", g->name, line.s)) cmd_err("group");
    cbuf_free(&line);
}

int main(int argc, char **argv)
{
    int c;
    const char *full = NULL, *group = NULL, *home = NULL, *shell = NULL, *others = NULL, *leave = NULL;
    bool append = false, move = false;
    struct cmd_user u;
    struct cmd_group g;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "c:g:G:ad:ms:r:", "comment:c gid:g groups:G append:a home:d move-home:m "
                           "shell:s remove:r")) != -1) {
        switch (c) {
        case 'c': full = cmd_optarg; break;
        case 'g': group = cmd_optarg; break;
        case 'G': others = cmd_optarg; break;
        case 'a': append = true; break;
        case 'd': home = cmd_optarg; break;
        case 'm': move = true; break;
        case 's': shell = cmd_optarg; break;
        case 'r': leave = cmd_optarg; break;
        }
    }
    if (argc - cmd_optind != 1) cmd_usage("one name is needed");
    const char *name = argv[cmd_optind];
    if (geteuid()) cmd_diex(1, "only root can do this");
    if (!cmd_user_find(name, &u)) cmd_diex(1, "no user %s", name);
    if ((full && strpbrk(full, ":\n")) || (home && strpbrk(home, ":\n")) || (shell && strpbrk(shell, ":\n")))
        cmd_diex(1, "':' is not possible here");
    if (home && home[0] != '/') cmd_diex(1, "the home directory must be a full path");
    if (shell && access(shell, X_OK)) cmd_diex(1, "%s is not a program", shell);
    if (group) {
        if (!cmd_group_find(group, &g)) cmd_diex(1, "no group %s", group);
        u.gid = g.gid;
    }
    if (others) {
        char list[256], *s;
        snprintf(list, sizeof(list), "%s", others);
        for (s = strtok(list, ","); s; s = strtok(NULL, ","))
            if (!cmd_group_find(s, &g)) cmd_diex(1, "no group %s", s);
    }
    if (leave && !cmd_group_find(leave, &g)) cmd_diex(1, "no group %s", leave);
    if (home && move && strcmp(home, u.home) && rename(u.home, home) && errno != ENOENT) cmd_die(1, "%s", u.home);
    if (full || group || home || shell) {
        struct cbuf line = {0};
        cbuf_printf(&line, "%s:x:%d:%d:%s:%s:%s", name, (int)u.uid, (int)u.gid, full ? full : u.full_name,
                    home ? home : u.home, shell ? shell : u.shell);
        if (!cmd_config_update("passwd", name, line.s)) cmd_die(1, "passwd");
        cbuf_free(&line);
    }
    if (leave) set_member(&g, name, false);
    if (others) {
        /* Collect first: the file is replaced by every update. */
        struct cmd_group *all = NULL;
        size_t n = 0;
        FILE *f = cmd_config_open("group");
        while (f && cmd_group_next(f, &g)) {
            all = cmd_realloc(all, (n + 1) * sizeof(*all));
            all[n++] = g;
        }
        if (f) fclose(f);
        for (size_t i = 0; i < n; i++) {
            bool listed = in_list(others, all[i].name);
            if (listed || !append) set_member(&all[i], name, listed);
        }
    }
    return cmd_finish();
}
