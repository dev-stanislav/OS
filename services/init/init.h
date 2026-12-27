/* Process 1: starts and supervises the services, reaps orphans, shuts down. */
#ifndef INIT_H
#define INIT_H

#include <cmd.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* --- main.c ------------------------------------------------------------------ */
/* Paths of the system; tests put everything below $INIT_ROOT. */
const char *sys_path(const char *path);         /* one of 8 rotating buffers */
int64_t now_ms(void);                           /* monotonic clock */
enum power { POWER_NONE, POWER_RESTART, POWER_OFF, POWER_HALT };
void request_power(enum power what, const char *who);

/* --- log.c: /Library/Logs/system.log --------------------------------------------- */
void log_open(void);
void log_line(const char *source, const char *text, size_t n);
void log_init(const char *fmt, ...) CMD_PRINTF(1, 2);   /* source "init" */
void log_alert(const char *fmt, ...) CMD_PRINTF(1, 2);  /* kernel log as well */
void log_close(void);

/* --- config.c ----------------------------------------------------------------------- */
#define MAX_SERVICES 48
#define MAX_ARGS 24
enum policy { RESTART_ALWAYS, RESTART_ON_FAILURE, RESTART_NEVER };
enum state {
    IDLE,               /* not wanted, or finished */
    WAITING,            /* for its time (back-off) or for the `wait=` path */
    RUNNING,
    STOPPING,           /* got SIGTERM */
    FAILED,             /* gave up after too many crashes */
    MISSING,            /* the program does not exist */
};
struct service {
    char name[32], user[CMD_NAME_MAX + 1], conditions[128], tty[64], wait[128], term[24];
    enum policy policy;
    int nice;
    char *text;                 /* memory of argv */
    char *argv[MAX_ARGS + 1];
    /* run time */
    enum state state;
    bool wanted;                /* conditions hold, or started by hand */
    bool manual;                /* started or stopped by hand: conditions do not count */
    bool again;                 /* start again as soon as it has stopped */
    bool removed;               /* no longer in the file */
    bool ran;                   /* `never` services run once */
    pid_t pid;
    int64_t started, deadline;  /* deadline: of WAITING, STOPPING */
    int64_t wait_until;
    int failures, restarts;
    int status;                 /* of the last run, as from waitpid() */
    int out;                    /* read end of its stdout and stderr, or -1 */
    struct cbuf line;
};
extern struct service services[MAX_SERVICES];
extern int service_count;
extern bool graphical;
void boot_screen(int percent);                  /* main.c */

void load_command_line(void);
bool boot_option(const char *name);             /* "safe", "console=ttyS0" */
bool conditions_hold(const char *conditions);
/* Reads /System/Config/services; keeps the state of known services. */
void load_services(void);

/* --- services.c ------------------------------------------------------------------------ */
struct service *find_service(const char *name);
void apply_conditions(void);                    /* start and stop what has to */
void start_service(struct service *s);
void stop_service(struct service *s);
void service_exited(pid_t pid, int status);     /* also called for orphans */
void service_output(struct service *s);
int64_t run_timers(void);                       /* returns the next deadline or -1 */
const char *state_name(const struct service *s);
char *describe_status(char out[64], int status);
/* Ends all services in reverse order, waits, kills what is left. */
void stop_everything(void);
pid_t run_program(const struct service *s, int out);
void reap(void);

/* --- control.c: /Temporary/run/init.sock -------------------------------------------------- */
void control_open(void);
int control_poll(struct pollfd *p);             /* adds descriptors, returns their number */
void control_events(const struct pollfd *p, int n);

#endif
