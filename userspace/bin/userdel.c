/* userdel - delete a user. */
#include <cmd.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: userdel [-r] [-f] NAME\n"
    "Delete a user.\n\n"
    "  -r  delete the home directory as well\n"
    "  -f  even if programs of the user are running\n";

int main(int argc, char **argv)
{
    int c;
    bool remove = false, force = false;
    struct cmd_user u;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "rf", "remove:r force:f")) != -1) {
        if (c == 'r') remove = true;
        if (c == 'f') force = true;
    }
    if (argc - cmd_optind != 1) cmd_usage("one name is needed");
    const char *name = argv[cmd_optind];
    if (geteuid()) cmd_diex(1, "only root can do this");
    if (!cmd_user_find(name, &u)) cmd_diex(1, "no user %s", name);
    if (!u.uid) cmd_diex(1, "%s is needed by the system", name);
    size_t n = 0;
    struct si_proc *p = minios_sysinfo_list(SYSINFO_PROCS, sizeof(*p), 0, &n);
    for (size_t i = 0; i < n && !force; i++)
        if (p[i].uid == u.uid) cmd_diex(1, "%s is running %s (process %d)", name, p[i].name, (int)p[i].pid);
    free(p);
    if (!cmd_config_update("passwd", name, NULL)) cmd_die(1, "passwd");
    if (!cmd_config_update("shadow", name, NULL)) cmd_err("shadow");
    struct cmd_group g, *member = NULL;
    size_t count = 0;
    FILE *f = cmd_config_open("group");
    while (f && cmd_group_next(f, &g)) {
        if (!cmd_member_of(&g, name)) continue;
        member = cmd_realloc(member, (count + 1) * sizeof(*member));
        member[count++] = g;
    }
    if (f) fclose(f);
    for (size_t i = 0; i < count; i++) {
        struct cbuf line = {0};
        cbuf_printf(&line, "%s:x:%d:", member[i].name, (int)member[i].gid);
        bool first = true;
        char *rest = member[i].members;
        for (char *s; (s = strsep(&rest, ","));) {
            if (!*s || !strcmp(s, name)) continue;
            cbuf_printf(&line, "%s%s", first ? "" : ",", s);
            first = false;
        }
        if (!cmd_config_update("group", member[i].name, line.s)) cmd_err("group");
        cbuf_free(&line);
    }
    free(member);
    /* Only a directory that really is this user's. */
    struct stat st;
    if (remove && !lstat(u.home, &st)) {
        if (!S_ISDIR(st.st_mode) || st.st_uid != u.uid) cmd_errx("%s does not belong to %s: not deleted", u.home, name);
        else cmd_remove_tree(u.home);
    }
    return cmd_finish();
}
