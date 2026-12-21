/* id, groups - who a user is. */
#include <cmd.h>
#include <string.h>
#include <unistd.h>

static const char help_id[] =
    "Usage: id [-u | -g | -G] [-n] [-r] [USER]\n"
    "Print the user and group numbers of this process or of a user.\n\n"
    "  -u  only the user   -g  only the main group   -G  all groups\n"
    "  -n  names instead of numbers   -r  real instead of effective numbers\n";
static const char help_groups[] =
    "Usage: groups [USER...]\n"
    "Print the groups of this process or of users.\n";

static gid_t list[64];
static int count;

/* The main group comes first, without repetitions. */
static void collect(const struct cmd_user *u, gid_t gid)
{
    gid_t all[64];
    int n = u ? cmd_groups_of(u, all, 64) : getgroups(64, all);
    count = 0;
    list[count++] = gid;
    for (int i = 0; i < n; i++) {
        int k = 0;
        while (k < count && list[k] != all[i]) k++;
        if (k == count && count < 64) list[count++] = all[i];
    }
}

static void print_groups(bool names)
{
    for (int i = 0; i < count; i++) {
        if (i) putchar(' ');
        if (names) fputs(cmd_gid_name(list[i]), stdout);
        else printf("%d", (int)list[i]);
    }
    putchar('\n');
}

static int groups_main(int argc, char **argv)
{
    struct cmd_user u;
    cmd_init(argc, argv, help_groups);
    if (argc < 2) collect(NULL, getegid()), print_groups(true);
    for (int i = 1; i < argc; i++) {
        if (!cmd_user_find(argv[i], &u)) {
            cmd_errx("no user %s", argv[i]);
            continue;
        }
        collect(&u, u.gid);
        printf("%s : ", u.name);
        print_groups(true);
    }
    return cmd_finish();
}

int main(int argc, char **argv)
{
    int c, only = 0;
    bool names = false, real = false;
    struct cmd_user u;
    if (!strcmp(cmd_basename(argv[0]), "groups")) return groups_main(argc, argv);
    cmd_init(argc, argv, help_id);
    while ((c = cmd_getopt(argc, argv, "ugGnr", "user:u group:g groups:G name:n real:r")) != -1) {
        if (c == 'n') names = true;
        else if (c == 'r') real = true;
        else if (only && only != c) cmd_usage("only one of -u, -g and -G is possible");
        else only = c;
    }
    if (argc - cmd_optind > 1) cmd_usage("too many arguments");
    if (names && !only) cmd_usage("-n needs -u, -g or -G");
    bool other = cmd_optind < argc;
    if (other && !cmd_user_find(argv[cmd_optind], &u)) cmd_diex(1, "no user %s", argv[cmd_optind]);
    uid_t uid = other ? u.uid : getuid(), euid = other ? u.uid : geteuid();
    gid_t gid = other ? u.gid : getgid(), egid = other ? u.gid : getegid();
    collect(other ? &u : NULL, egid);
    if (only == 'u' || only == 'g') {
        long long n = only == 'u' ? (real ? uid : euid) : (real ? gid : egid);
        if (names) puts(only == 'u' ? cmd_uid_name((uid_t)n) : cmd_gid_name((gid_t)n));
        else printf("%lld\n", n);
    } else if (only) {
        print_groups(names);
    } else {
        printf("uid=%d(%s)", (int)uid, cmd_uid_name(uid));
        printf(" gid=%d(%s)", (int)gid, cmd_gid_name(gid));
        if (euid != uid) printf(" euid=%d(%s)", (int)euid, cmd_uid_name(euid));
        if (egid != gid) printf(" egid=%d(%s)", (int)egid, cmd_gid_name(egid));
        for (int i = 0; i < count; i++) printf("%s%d(%s)", i ? "," : " groups=", (int)list[i], cmd_gid_name(list[i]));
        putchar('\n');
    }
    return cmd_finish();
}
