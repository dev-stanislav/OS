/* chown - change owner and group; chgrp.c includes this file. */
#include <cmd.h>
#include <string.h>
#include <unistd.h>

#ifdef CHGRP
static const char help[] =
    "Usage: chgrp [-Rhv] group file...\n"
    "Change the group of files.  Groups are names or numbers.\n\n"
#else
static const char help[] =
    "Usage: chown [-Rhv] [user][:[group]] file...\n"
    "Change the owner, the group or both.  Users and groups are names or\n"
    "numbers; \"user:\" means the main group of the user.\n\n"
#endif
    "  -R  directories with everything inside\n"
    "  -h  change symbolic links instead of their targets\n"
    "  -v  print every file that is changed\n";

static uid_t uid = (uid_t)-1;
static gid_t gid = (gid_t)-1;
static bool recursive, links, verbose;

static void parse_group(const char *text)
{
    struct cmd_group g;
    long long n;
    if (cmd_group_find(text, &g)) gid = g.gid;
    else if (cmd_number(text, 0, 0xfffffffeLL, &n)) gid = (gid_t)n;
    else cmd_diex(1, "'%s': unknown group", text);
}

#ifndef CHGRP
static void parse_user(char *text)
{
    struct cmd_user u;
    long long n;
    char *colon = strchr(text, ':');
    if (colon) *colon++ = 0;
    if (*text) {
        bool known = cmd_user_find(text, &u);
        if (known) uid = u.uid;
        else if (cmd_number(text, 0, 0xfffffffeLL, &n)) uid = (uid_t)n, known = cmd_user_by_id(uid, &u);
        else cmd_diex(1, "'%s': unknown user", text);
        if (colon && !*colon && known) gid = u.gid;
    }
    if (colon && *colon) parse_group(colon);
}
#endif

static int visit(const struct cmd_entry *e, void *context)
{
    bool link = links || (recursive && e->depth);       /* never leave the tree */
    (void)context;
    if (link ? lchown(e->path, uid, gid) : chown(e->path, uid, gid)) cmd_err("%s", e->path);
    else if (verbose) printf("changed '%s'\n", e->path);
    return recursive ? CMD_WALK_NEXT : CMD_WALK_PRUNE;
}

int main(int argc, char **argv)
{
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "Rhv", "recursive:R no-dereference:h verbose:v")) != -1) {
        if (c == 'R') recursive = true;
        if (c == 'h') links = true;
        if (c == 'v') verbose = true;
    }
    if (argc - cmd_optind < 2) cmd_usage("owner and file names expected");
#ifdef CHGRP
    parse_group(argv[cmd_optind++]);
#else
    parse_user(argv[cmd_optind++]);
#endif
    for (int i = cmd_optind; i < argc; i++) cmd_walk(argv[i], links ? 0 : CMD_WALK_FOLLOW_ROOT, visit, NULL);
    return cmd_finish();
}
