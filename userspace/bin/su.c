/* su - run a shell or a command as another user. */
#include <cmd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: su [-] [-c COMMAND] [USER]\n"
    "Become another user (root by default).  Everyone but root is asked for the\n"
    "password of that user, and only members of wheel can become root.\n\n"
    "  -, -l       login shell: a new environment in the user's home directory\n"
    "  -c COMMAND  run only this command\n";

int main(int argc, char **argv)
{
    int c;
    bool login = false;
    const char *command = NULL, *name = "root";
    char password[256];
    struct cmd_user u;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "lc:", "login:l command:c")) != -1) {
        if (c == 'l') login = true;
        if (c == 'c') command = cmd_optarg;
    }
    for (int i = cmd_optind; i < argc; i++) {
        if (!strcmp(argv[i], "-")) login = true;
        else if (i == argc - 1) name = argv[i];
        else cmd_usage("too many arguments");
    }
    uid_t me = getuid();
    if (geteuid()) cmd_diex(1, "su must belong to root with the set-uid bit");
    bool known = cmd_user_find(name, &u);
    if (me) {
        if (!cmd_read_password("Password: ", password, sizeof(password))) return 1;
        bool good = known && cmd_password_check(name, password) && (u.uid || cmd_is_wheel(me));
        explicit_bzero(password, sizeof(password));
        if (!good) {
            nanosleep(&(struct timespec){.tv_sec = 2}, NULL);
            cmd_diex(1, "not allowed");
        }
    }
    if (!known) cmd_diex(1, "no user %s", name);
    if (!cmd_become(&u, login)) cmd_die(1, "cannot become %s", name);
    if (login && chdir(u.home)) cmd_err("%s", u.home);
    const char *shell = u.shell[0] ? u.shell : "/System/Commands/sh";
    struct cbuf title = {0};
    cbuf_printf(&title, "%s%s", login ? "-" : "", cmd_basename(shell));
    char *args[] = {title.s, command ? "-c" : NULL, (char *)command, NULL};
    execv(shell, args);
    cmd_die(errno == ENOENT ? 127 : 126, "%s", shell);
}
