/* groupadd - create or delete a group. */
#include <cmd.h>
#include <unistd.h>

static const char help[] =
    "Usage: groupadd [-g GID] NAME\n"
    "       groupadd -d NAME\n"
    "Create a group, or delete (-d) one that is no user's main group.\n";

int main(int argc, char **argv)
{
    int c;
    long long gid = -1;
    bool delete = false;
    struct cmd_group g;
    struct cmd_user u;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "g:d", "gid:g delete:d")) != -1) {
        if (c == 'd') delete = true;
        else if (!cmd_number(cmd_optarg, 1, 60000, &gid)) cmd_usage("-g needs a number up to 60000");
    }
    if (argc - cmd_optind != 1) cmd_usage("one name is needed");
    const char *name = argv[cmd_optind];
    if (geteuid()) cmd_diex(1, "only root can do this");
    bool exists = cmd_group_find(name, &g);
    if (delete) {
        if (!exists) cmd_diex(1, "no group %s", name);
        if (!g.gid) cmd_diex(1, "group %s is needed by the system", name);
        FILE *f = cmd_config_open("passwd");
        while (f && cmd_user_next(f, &u)) if (u.gid == g.gid) cmd_diex(1, "%s is the main group of %s", name, u.name);
        if (f) fclose(f);
        if (!cmd_config_update("group", name, NULL)) cmd_die(1, "group");
        return 0;
    }
    if (!cmd_valid_account_name(name)) cmd_diex(1, "'%s' is not a possible name: a-z, 0-9, - and _", name);
    if (exists) cmd_diex(1, "group %s exists", name);
    if (gid < 0) for (gid = 1000; gid < 60000 && cmd_group_by_id((gid_t)gid, &g);) gid++;
    else if (cmd_group_by_id((gid_t)gid, &g)) cmd_diex(1, "number %lld belongs to %s", gid, g.name);
    struct cbuf line = {0};
    cbuf_printf(&line, "%s:x:%lld:", name, gid);
    if (!cmd_config_update("group", name, line.s)) cmd_die(1, "group");
    return cmd_finish();
}
