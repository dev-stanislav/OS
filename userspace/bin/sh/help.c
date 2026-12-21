/* The command overview.  tests/host/shell checks that this table and the
 * programs in userspace/bin agree; what is not installed is not shown. */
#include "sh.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const struct command_info command_table[] = {
    {"Files", "ls", "list files"},
    {"Files", "cat", "print files"},
    {"Files", "cp", "copy files and directories"},
    {"Files", "mv", "move or rename"},
    {"Files", "rm", "remove files and directories"},
    {"Files", "mkdir", "create directories"},
    {"Files", "rmdir", "remove empty directories"},
    {"Files", "touch", "create files, set their times"},
    {"Files", "ln", "create links"},
    {"Files", "readlink", "print where a link points"},
    {"Files", "realpath", "print the absolute path"},
    {"Files", "stat", "show everything about a file"},
    {"Files", "chmod", "change permissions"},
    {"Files", "chown", "change the owner"},
    {"Files", "chgrp", "change the group"},
    {"Files", "find", "search for files"},
    {"Files", "tar", "pack and unpack archives"},
    {"Files", "gzip", "compress files"},
    {"Files", "gunzip", "unpack .gz files"},
    {"Files", "zip", "create ZIP archives"},
    {"Files", "unzip", "unpack ZIP archives"},
    {"Files", "du", "space used by directories"},
    {"Files", "basename", "last part of a path"},
    {"Files", "dirname", "path without its last part"},
    {"Files", "cmp", "compare two files"},
    {"Files", "diff", "differences between two files"},
    {"Files", "md5sum", "MD5 checksums"},
    {"Files", "sha256sum", "SHA-256 checksums"},
    {"Files", "hexdump", "show bytes"},
    {"Files", "base64", "encode or decode Base64"},
    {"Text", "edit", "text editor"},
    {"Text", "less", "read text page by page"},
    {"Text", "grep", "find lines that match"},
    {"Text", "sed", "edit text in a pipeline"},
    {"Text", "sort", "sort lines"},
    {"Text", "uniq", "drop repeated lines"},
    {"Text", "cut", "select columns"},
    {"Text", "tr", "replace characters"},
    {"Text", "wc", "count lines, words, bytes"},
    {"Text", "head", "first lines"},
    {"Text", "tail", "last lines, follow a file"},
    {"Text", "tee", "write to files and the screen"},
    {"Text", "xargs", "build commands from input"},
    {"Text", "seq", "count"},
    {"Text", "yes", "repeat a line for ever"},
    {"Processes", "ps", "list processes"},
    {"Processes", "top", "watch processes"},
    {"Processes", "killall", "signal processes by name"},
    {"Processes", "pidof", "find process numbers"},
    {"Processes", "nice", "run with another priority"},
    {"Processes", "sleep", "wait"},
    {"Processes", "env", "run with other variables"},
    {"Processes", "printenv", "print variables"},
    {"Processes", "service", "control system services"},
    {"System", "about", "about MiniOS"},
    {"System", "minifetch", "system summary"},
    {"System", "uname", "system name and version"},
    {"System", "uptime", "time since start, load"},
    {"System", "date", "show or set the clock"},
    {"System", "cal", "calendar"},
    {"System", "free", "memory use"},
    {"System", "df", "disk space"},
    {"System", "mount", "show or attach filesystems"},
    {"System", "umount", "detach filesystems"},
    {"System", "sync", "write everything to disk"},
    {"System", "dmesg", "kernel messages"},
    {"System", "lspci", "PCI devices"},
    {"System", "lsblk", "disks and partitions"},
    {"System", "hostname", "show or set the computer name"},
    {"System", "minipkg", "install and remove software"},
    {"System", "reboot", "restart"},
    {"System", "poweroff", "switch off"},
    {"System", "shutdown", "switch off or restart, perhaps later"},
    {"Accounts", "whoami", "your user name"},
    {"Accounts", "id", "user and group numbers"},
    {"Accounts", "groups", "groups of a user"},
    {"Accounts", "su", "become another user"},
    {"Accounts", "passwd", "change a password"},
    {"Accounts", "login", "start a session"},
    {"Accounts", "useradd", "create a user"},
    {"Accounts", "usermod", "change a user"},
    {"Accounts", "userdel", "delete a user"},
    {"Accounts", "groupadd", "create a group"},
    {"Network", "ip", "addresses, routes, interfaces"},
    {"Network", "ping", "test a connection"},
    {"Network", "netstat", "open connections"},
    {"Network", "nslookup", "look up a name"},
    {"Network", "curl", "fetch files from the web"},
    {"Network", "nc", "talk TCP or UDP"},
    {"Terminal", "clear", "clear the screen"},
    {"Terminal", "reset", "repair the terminal"},
    {"Terminal", "stty", "terminal settings"},
    {"Terminal", "tty", "name of the terminal"},
    {NULL, NULL, NULL},
};

static bool installed(const char *name)
{
    char *path = find_command(name, var_get("PATH"));
    bool ok = path && !access(path, X_OK);
    free(path);
    return ok;
}

int builtin_help(int argc, char **argv)
{
    if (argc > 1) {
        const struct builtin *b = builtin_find(argv[1]);
        if (b) return printf("%s: %s (shell builtin)\n", b->name, b->help), 0;
        for (const struct command_info *c = command_table; c->name; c++)
            if (!strcmp(c->name, argv[1])) {
                printf("%s: %s\nRun '%s --help' for its options.\n", c->name, c->text, c->name);
                return 0;
            }
        sh_error("help: %s: not known here; try '%s --help'", argv[1], argv[1]);
        return 1;
    }
    bool color = cmd_want_color(stdout);
    const char *on = color ? "\033[1m" : "", *off = color ? "\033[0m" : "", *group = "";
    printf("%sShell%s\n", on, off);
    for (const struct builtin *b = builtins; b->name; b++) printf("  %-10s %s\n", b->name, b->help);
    for (const struct command_info *c = command_table; c->name; c++) {
        if (!installed(c->name)) continue;
        if (strcmp(group, c->group)) printf("%s%s%s\n", on, c->group, off);
        group = c->group;
        printf("  %-10s %s\n", c->name, c->text);
    }
    printf("\n'help NAME' or 'NAME --help' tells more.  Tab completes names, Ctrl-R searches\n"
           "the history, 'command | less' shows long output page by page.\n");
    return 0;
}
