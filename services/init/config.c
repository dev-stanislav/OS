/* /System/Config/services and the conditions in it.
 *
 *   name  restart  user  conditions  [option=value...]  command [argument...]
 *
 * Fields are separated by blanks, "double quotes" keep blanks, # starts a
 * comment.  docs/COMMANDS.md describes the format for people. */
#include "init.h"

#include <ctype.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct service services[MAX_SERVICES];
int service_count;
bool graphical;
static char command_line[512];

void load_command_line(void)
{
    ssize_t n = minios_sysinfo(SYSINFO_CMDLINE, command_line, sizeof(command_line) - 1, 0);
    command_line[n < 0 ? 0 : n < (ssize_t)sizeof(command_line) ? n : (ssize_t)sizeof(command_line) - 1] = 0;
}

bool boot_option(const char *name)
{
    size_t n = strlen(name);
    for (const char *p = command_line; *p;) {
        size_t len = strcspn(p, " \t\n");
        if (len == n && !memcmp(p, name, n)) return true;
        p += len;
        p += strspn(p, " \t\n");
    }
    return false;
}

static bool condition(const char *name)
{
    if (!strcmp(name, "graphical")) return graphical;
    if (!strcmp(name, "text")) return !graphical;
    if (!strcmp(name, "live")) {
        struct si_system s;
        return minios_sysinfo(SYSINFO_SYSTEM, &s, sizeof(s), 0) == sizeof(s) && (s.flags & SI_FLAG_LIVE);
    }
    return boot_option(name);
}

bool conditions_hold(const char *conditions)
{
    char list[128];
    if (!strcmp(conditions, "-")) return true;
    snprintf(list, sizeof(list), "%s", conditions);
    for (char *s = list, *next; s; s = next) {
        next = strchr(s, ',');
        if (next) *next++ = 0;
        bool negate = *s == '!';
        if (condition(s + negate) == negate) return false;
    }
    return true;
}

/* Splits in place; returns the number of words or -1. */
static int split(char *text, char **words, int max)
{
    int n = 0;
    char *out = text;
    for (char *s = text;;) {
        while (isspace((unsigned char)*s)) s++;
        if (!*s || *s == '#') break;
        if (n == max) return -1;
        words[n++] = out;
        for (bool quoted = false; *s && (quoted || !isspace((unsigned char)*s)); s++) {
            if (*s == '"') quoted = !quoted;
            else if (*s == '\\' && quoted && s[1]) *out++ = *++s;
            else *out++ = *s;
        }
        if (*s) s++;
        *out++ = 0;
    }
    return n;
}

static bool copy(char *out, size_t size, const char *s)
{
    return snprintf(out, size, "%s", s) < (int)size;
}

/* One line; NULL if it is fine, "" for an empty one, otherwise the problem. */
static const char *parse_line(char *text, struct service *s)
{
    char *words[MAX_ARGS + 12];
    int n = split(text, words, (int)CMD_COUNT(words)), i;
    long long number;
    if (!n) return "";
    if (n < 0) return "too many words";
    if (n < 5) return "name, restart, user, conditions and command are needed";
    if (!copy(s->name, sizeof(s->name), words[0]) || !cmd_valid_account_name(s->name)) return "bad service name";
    if (!strcmp(words[1], "always")) s->policy = RESTART_ALWAYS;
    else if (!strcmp(words[1], "on-failure")) s->policy = RESTART_ON_FAILURE;
    else if (!strcmp(words[1], "never")) s->policy = RESTART_NEVER;
    else return "restart must be always, on-failure or never";
    if (!copy(s->user, sizeof(s->user), strcmp(words[2], "-") ? words[2] : "root")) return "user name too long";
    if (!copy(s->conditions, sizeof(s->conditions), words[3])) return "conditions too long";
    copy(s->term, sizeof(s->term), "xterm");
    for (i = 4; i < n && words[i][0] != '/'; i++) {
        char *value = strchr(words[i], '=');
        if (!value) return "a command must be a full path";
        *value++ = 0;
        bool good = false;
        if (!strcmp(words[i], "tty")) good = copy(s->tty, sizeof(s->tty), value);
        else if (!strcmp(words[i], "wait")) good = copy(s->wait, sizeof(s->wait), value);
        else if (!strcmp(words[i], "term")) good = copy(s->term, sizeof(s->term), value);
        else if (!strcmp(words[i], "nice")) good = cmd_number(value, -20, 19, &number), s->nice = (int)number;
        if (!good) return "unknown option or bad value";
    }
    if (i == n) return "missing command";
    if (n - i > MAX_ARGS) return "too many arguments";
    for (int k = 0; i < n; i++) s->argv[k++] = words[i];
    return NULL;
}

/* A system without a readable configuration must still be reachable. */
static const char fallback[] = "console always root - tty=/dev/console /System/Commands/login\n";

void load_services(void)
{
    struct cbuf line = {0};
    int number = 0;
    FILE *f = cmd_config_open("services");
    if (!f) {
        log_alert("cannot read the list of services, starting only a login");
        f = fmemopen((void *)fallback, sizeof(fallback) - 1, "r");
    }
    for (int i = 0; i < service_count; i++) services[i].removed = true;
    while (f && cmd_getline(f, &line, NULL)) {
        struct service s = {.out = -1};
        s.text = cmd_strdup(line.s);
        number++;
        const char *problem = parse_line(s.text, &s);
        struct service *old = problem ? NULL : find_service(s.name);
        if (!problem && old && !old->removed) problem = "this name is already used";
        if (!problem && !old && service_count == MAX_SERVICES) problem = "too many services";
        if (problem) {
            if (*problem) log_alert("services, line %d: %s", number, problem);
            free(s.text);
            continue;
        }
        if (old) {
            s.state = old->state, s.wanted = old->wanted, s.manual = old->manual, s.again = old->again;
            s.ran = old->ran, s.pid = old->pid, s.started = old->started, s.deadline = old->deadline;
            s.wait_until = old->wait_until, s.failures = old->failures, s.restarts = old->restarts;
            s.status = old->status, s.out = old->out, s.line = old->line;
            if (s.state == MISSING || s.state == FAILED) s.state = IDLE, s.failures = 0;
            free(old->text);
        } else {
            old = &services[service_count++];
        }
        *old = s;
    }
    if (f) fclose(f);
    cbuf_free(&line);
}
