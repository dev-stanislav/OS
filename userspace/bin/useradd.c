/* useradd - create a user. */
#include <cmd.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: useradd [options] NAME\n"
    "Create a user with a home directory.  Set the password with passwd.\n\n"
    "  -c TEXT   full name                   -u UID    user number (next free)\n"
    "  -g GROUP  main group (users)          -G A,B    other groups, e.g. wheel\n"
    "  -d PATH   home directory (/Users/NAME)  -s PATH  shell\n"
    "  -M        do not create the home directory\n";

int main(int argc, char **argv)
{
    int c;
    long long uid = -1;
    const char *full = "", *group = "users", *home = NULL, *shell = "/System/Commands/sh";
    char *others = NULL;
    bool make_home = true;
    struct cmd_user u;
    struct cmd_group g;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "c:u:g:G:d:s:mM", "comment:c uid:u gid:g groups:G home:d shell:s "
                           "create-home:m no-create-home:M")) != -1) {
        switch (c) {
        case 'c': full = cmd_optarg; break;
        case 'u': if (!cmd_number(cmd_optarg, 1, 60000, &uid)) cmd_usage("-u needs a number up to 60000"); break;
        case 'g': group = cmd_optarg; break;
        case 'G': others = cmd_optarg; break;
        case 'd': home = cmd_optarg; break;
        case 's': shell = cmd_optarg; break;
        case 'M': make_home = false; break;
        }
    }
    if (argc - cmd_optind != 1) cmd_usage("one name is needed");
    const char *name = argv[cmd_optind];
    if (geteuid()) cmd_diex(1, "only root can do this");
    if (!cmd_valid_account_name(name)) cmd_diex(1, "'%s' is not a possible name: a-z, 0-9, - and _", name);
    if (cmd_user_find(name, &u)) cmd_diex(1, "user %s exists", name);
    if (strpbrk(full, ":\n") || (home && strpbrk(home, ":\n")) || strpbrk(shell, ":\n")) cmd_diex(1, "':' is not possible here");
    if (home && home[0] != '/') cmd_diex(1, "the home directory must be a full path");
    if (access(shell, X_OK)) cmd_diex(1, "%s is not a program", shell);
    if (!cmd_group_find(group, &g)) cmd_diex(1, "no group %s", group);
    if (uid < 0) for (uid = 1000; uid < 60000 && cmd_user_by_id((uid_t)uid, &u);) uid++;
    else if (cmd_user_by_id((uid_t)uid, &u)) cmd_diex(1, "number %lld belongs to %s", uid, u.name);
    /* Check all groups before changing anything. */
    struct cmd_group other;
    char list[256];
    snprintf(list, sizeof(list), "%s", others ? others : "");
    for (char *s = strtok(list, ","); s; s = strtok(NULL, ","))
        if (!cmd_group_find(s, &other)) cmd_diex(1, "no group %s", s);
    struct cbuf line = {0}, path = {0};
    if (home) cbuf_str(&path, home);
    else cbuf_printf(&path, "/Users/%s", name);
    cbuf_printf(&line, "%s:x:%lld:%d:%s:%s:%s", name, uid, (int)g.gid, full, path.s, shell);
    if (!cmd_config_update("passwd", name, line.s)) cmd_die(1, "passwd");
    cbuf_reset(&line);
    cbuf_printf(&line, "%s:!::0:99999:7:::", name);
    if (!cmd_config_update("shadow", name, line.s)) cmd_err("shadow");
    snprintf(list, sizeof(list), "%s", others ? others : "");
    for (char *s = strtok(list, ","); s; s = strtok(NULL, ",")) {
        if (!cmd_group_find(s, &other) || cmd_member_of(&other, name)) continue;
        cbuf_reset(&line);
        cbuf_printf(&line, "%s:x:%d:%s%s%s", other.name, (int)other.gid, other.members, other.members[0] ? "," : "", name);
        if (!cmd_config_update("group", other.name, line.s)) cmd_err("group");
    }
    if (make_home && cmd_user_find(name, &u) && !cmd_create_home(&u, u.home)) cmd_err("%s", u.home);
    return cmd_finish();
}
