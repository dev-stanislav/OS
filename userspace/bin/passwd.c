/* passwd - change a password. */
#include <cmd.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: passwd [-l | -u | -S] [USER]\n"
    "Change your password; root can change the password of every user.\n\n"
    "  -l  lock the account (no password fits)   -u  unlock it\n"
    "  -S  show whether the account has a password\n";

/* Field 2 of the shadow record. */
static bool read_hash(const char *user, char *out, size_t size)
{
    char line[512];
    if (!cmd_config_record("shadow", user, line, sizeof(line))) return false;
    char *hash = strchr(line, ':');
    if (!hash++) return false;
    hash[strcspn(hash, ":")] = 0;
    snprintf(out, size, "%s", hash);
    return true;
}

/* Puts "!" in front of the hash, or takes it away again. */
static void set_lock(const char *user, bool lock)
{
    char line[512], changed[520];
    if (!cmd_config_record("shadow", user, line, sizeof(line))) cmd_diex(1, "no password entry for %s", user);
    char *hash = strchr(line, ':');
    if (!hash) cmd_diex(1, "damaged password entry for %s", user);
    hash++;
    bool locked = *hash == '!';
    if (locked == lock) return;
    if (!lock && (hash[1] == ':' || !hash[1])) cmd_diex(1, "%s has no password: set one with passwd %s", user, user);
    snprintf(changed, sizeof(changed), "%.*s%s%s", (int)(hash - line), line, lock ? "!" : "", hash + locked);
    if (!cmd_config_update("shadow", user, changed)) cmd_die(1, "shadow");
}

int main(int argc, char **argv)
{
    int c, action = 0;
    char old[256], first[256], second[256], hash[256] = "";
    struct cmd_user u;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "luS", "lock:l unlock:u status:S")) != -1) action = c;
    uid_t me = getuid();
    if (argc - cmd_optind > 1) cmd_usage("too many arguments");
    if (cmd_optind < argc ? !cmd_user_find(argv[cmd_optind], &u) : !cmd_user_by_id(me, &u))
        cmd_diex(1, "no user %s", cmd_optind < argc ? argv[cmd_optind] : "for this session");
    if (geteuid()) cmd_diex(1, "passwd must belong to root with the set-uid bit");
    if (me && (action == 'l' || action == 'u' || u.uid != me)) cmd_diex(1, "only root can do this");
    if (action == 'S') {
        bool found = read_hash(u.name, hash, sizeof(hash));
        printf("%s: %s\n", u.name, !found || !strcmp(hash, "!") || hash[0] == '*' ? "no password"
               : hash[0] == '!' ? "locked" : !hash[0] ? "empty password" : "password set");
        return cmd_finish();
    }
    if (action) {
        set_lock(u.name, action == 'l');
        return 0;
    }
    printf("Changing the password of %s\n", u.name);
    fflush(stdout);
    if (me) {
        if (!cmd_read_password("Current password: ", old, sizeof(old))) return 1;
        if (!cmd_password_check(u.name, old)) {
            nanosleep(&(struct timespec){.tv_sec = 2}, NULL);
            cmd_diex(1, "wrong password");
        }
    }
    if (!cmd_read_password("New password: ", first, sizeof(first))) return 1;
    if (!first[0]) cmd_diex(1, "an empty password is not possible");
    if (me && strlen(first) < 4) cmd_diex(1, "the password is too short (4 characters at least)");
    if (!cmd_read_password("Repeat it: ", second, sizeof(second))) return 1;
    if (strcmp(first, second)) cmd_diex(1, "the passwords are different");
    if (!cmd_password_set(u.name, first)) cmd_die(1, "cannot change the password");
    explicit_bzero(old, sizeof(old));
    explicit_bzero(first, sizeof(first));
    explicit_bzero(second, sizeof(second));
    puts("Password changed");
    return cmd_finish();
}
