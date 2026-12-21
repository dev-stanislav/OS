/* Shared code of the MiniOS command line programs: diagnostics, options,
 * text and column output, file helpers, accounts, hashes, terminal keys. */
#ifndef CMD_H
#define CMD_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#define _Noreturn [[noreturn]]
#endif

#define CMD_PRINTF(f, a) __attribute__((format(printf, f, a)))
#define CMD_COUNT(a) (sizeof(a) / sizeof(*(a)))

/* --- diagnostics and exit status (basic.c) -------------------------------- */
extern const char *cmd_name;            /* argv[0] without directories */
extern int cmd_status;                  /* set to 1 by cmd_err/cmd_errx */
extern int cmd_usage_status;            /* exit status of usage errors: 1 */

/* Remembers the name and the help text; a first argument of --help prints it. */
void cmd_init(int argc, char **argv, const char *help);
void cmd_err(const char *fmt, ...) CMD_PRINTF(1, 2);    /* with strerror(errno) */
void cmd_errx(const char *fmt, ...) CMD_PRINTF(1, 2);
_Noreturn void cmd_die(int status, const char *fmt, ...) CMD_PRINTF(2, 3);
_Noreturn void cmd_diex(int status, const char *fmt, ...) CMD_PRINTF(2, 3);
/* "name: message" and a pointer to --help; NULL prints only the pointer. */
_Noreturn void cmd_usage(const char *fmt, ...) CMD_PRINTF(1, 2);
/* Flushes stdout; a write error turns the status into failure. */
int cmd_finish(void);

/* --- options -----------------------------------------------------------------
 * Short options as in getopt(3), and "name:c name:c" for long ones.  "x:"
 * takes an argument, "x?" one only if attached (-xARG, --long=ARG), '#' stands
 * for -NUMBER.  Operands may come before options unless `shorts` starts with
 * '+'.  Returns -1 at the end; argv[cmd_optind...] are the operands. */
int cmd_getopt(int argc, char **argv, const char *shorts, const char *longs);
extern char *cmd_optarg;
extern int cmd_optind;

/* --- memory: these never return NULL ------------------------------------------ */
void *cmd_alloc(size_t size);
void *cmd_realloc(void *p, size_t size);
char *cmd_strdup(const char *s);
char *cmd_strndup(const char *s, size_t n);

struct cbuf {                           /* growing text, always terminated */
    char *s;
    size_t n, cap;
};
void cbuf_reserve(struct cbuf *b, size_t extra);
void cbuf_putc(struct cbuf *b, char c);
void cbuf_add(struct cbuf *b, const char *s, size_t n);
void cbuf_str(struct cbuf *b, const char *s);
void cbuf_printf(struct cbuf *b, const char *fmt, ...) CMD_PRINTF(2, 3);
void cbuf_reset(struct cbuf *b);        /* keeps the memory, "" */
void cbuf_free(struct cbuf *b);

/* --- numbers and questions ------------------------------------------------------ */
char *cmd_human(char out[16], uint64_t bytes);          /* 1023, 1.5K, 20M */
bool cmd_number(const char *s, long long min, long long max, long long *out);
bool cmd_size(const char *s, long long *out);           /* 10k, 2M, 1G */
bool cmd_duration(const char *s, double *seconds);      /* 1.5, 2m, 1h, 1d */
/* "2026-01-31 12:00[:30][Z]", "2026-01-31", "12:00", "@1700000000", "now",
 * "yesterday", "+3 days", "2 hours ago"; local time without Z. */
bool cmd_parse_date(const char *s, struct timespec *out);
bool cmd_confirm(const char *fmt, ...) CMD_PRINTF(1, 2);/* asks on stderr */
int cmd_signal_number(const char *name);                /* TERM, SIGTERM, 15; -1 */
const char *cmd_signal_name(int sig);                   /* "TERM" or NULL */
/* Reads a line without its newline; false at the end of input. */
bool cmd_getline(FILE *in, struct cbuf *line, bool *had_newline);
/* fopen() for reading; "-" is stdin.  Reports errors; refuses directories. */
FILE *cmd_open(const char *path);
void cmd_close(FILE *f, const char *path);

/* --- UTF-8 and columns (text.c) --------------------------------------------------- */
/* Decodes one character (invalid bytes give U+FFFD) and advances *s. */
uint32_t cmd_utf8_next(const char **s, const char *end);
int cmd_utf8_put(char out[4], uint32_t c);              /* returns the length */
int cmd_char_width(uint32_t c);                         /* 0, 1 or 2 cells */
int cmd_text_width(const char *s, size_t n);
/* Prints text with control characters replaced by '?' (safe for terminals). */
void cmd_print_safe(FILE *out, const char *s, size_t n);
struct cmd_cell {
    const char *text;                   /* may contain colour sequences */
    int width;
};
void cmd_columns(FILE *out, const struct cmd_cell *cells, size_t n, int width);
/* Shell patterns: * ? [a-z] [!a-z] [[:alpha:]] and backslash. */
#define CMD_MATCH_PATHNAME 1            /* '/' only matches itself */
#define CMD_MATCH_PERIOD 2              /* a leading '.' must be explicit */
#define CMD_MATCH_NOCASE 4
bool cmd_match(const char *pattern, const char *text, int flags);

/* --- files (files.c) ----------------------------------------------------------------- */
char *cmd_mode_string(char out[11], mode_t mode);       /* "drwxr-xr-x" */
char cmd_type_char(mode_t mode);
/* Octal or symbolic mode; `umask_bits` applies when no "ugoa" is given. */
bool cmd_parse_mode(const char *text, mode_t old, bool is_dir, mode_t umask_bits, mode_t *out);
const char *cmd_basename(const char *path);             /* last component */
char *cmd_join(const char *dir, const char *name);      /* allocated */
bool cmd_is_dir(const char *path);
bool cmd_write_all(int fd, const void *data, size_t n);
bool cmd_mkdirs(const char *path, mode_t mode);         /* mkdir -p */

struct cmd_entry {
    const char *path;                   /* starts with the walk's root path */
    const char *name;                   /* last component */
    struct stat st;                     /* lstat; the root may be followed */
    int depth;                          /* 0 = root */
    bool post;                          /* second visit of a directory */
};
enum { CMD_WALK_NEXT, CMD_WALK_PRUNE, CMD_WALK_STOP };
#define CMD_WALK_FOLLOW_ROOT 1
#define CMD_WALK_POST 2                 /* visit directories again afterwards */
#define CMD_WALK_XDEV 4                 /* stay on one filesystem */
typedef int (*cmd_visit)(const struct cmd_entry *entry, void *context);
/* Visits in name order.  Errors are reported and skipped; returns false if
 * the visitor stopped the walk. */
bool cmd_walk(const char *path, unsigned flags, cmd_visit visit, void *context);

struct cmd_copy {
    bool recursive, preserve, force, interactive, verbose, no_deref;
};
bool cmd_copy_data(int in, int out, const char *from, const char *to);
/* Copies a file or (recursive) a tree to exactly `to`. */
bool cmd_copy(const char *from, const char *to, const struct cmd_copy *options);
/* Removes a tree, reporting problems. */
bool cmd_remove_tree(const char *path);

/* --- terminal (term.c) ----------------------------------------------------------------- */
bool cmd_term_size(int *rows, int *cols);       /* false: 24x80 assumed */
bool cmd_want_color(FILE *out);                 /* a terminal, not TERM=dumb */
bool cmd_raw_begin(int fd);                     /* no echo, no signals, 1 byte */
void cmd_raw_end(void);                         /* restores; safe to repeat */
enum {
    KEY_NONE = -1,                      /* timeout */
    KEY_EOF = -2,
    KEY_UP = 0x110000, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_END,
    KEY_PGUP, KEY_PGDN, KEY_DEL, KEY_INS, KEY_WORD_LEFT, KEY_WORD_RIGHT,
    KEY_CTRL_HOME, KEY_CTRL_END, KEY_PASTE_BEGIN, KEY_PASTE_END, KEY_RESIZE,
    KEY_F1, KEY_UNKNOWN,
    KEY_ALT = 0x200000,                 /* + character */
};
#define KEY_CTRL(c) ((c) & 0x1f)
/* One key press from a raw terminal: a character or KEY_*.  -1 waits. */
int cmd_read_key(int fd, int timeout_ms);
bool cmd_key_pending(int fd);           /* more input is already waiting */

/* --- echo, printf, test: shared by the shell and the programs (words.c) ------
 * They write to stdout and return the exit status. */
int cmd_echo(int argc, char **argv);
int cmd_printf(int argc, char **argv);
int cmd_test(int argc, char **argv);    /* also as "[", which needs "]" */

/* --- hashes (hash.c) ---------------------------------------------------------------------- */
struct cmd_md5 {
    uint32_t h[4];
    uint64_t length;
    uint8_t block[64];
};
struct cmd_sha256 {
    uint32_t h[8];
    uint64_t length;
    uint8_t block[64];
};
void cmd_md5_init(struct cmd_md5 *c);
void cmd_md5_update(struct cmd_md5 *c, const void *data, size_t n);
void cmd_md5_final(struct cmd_md5 *c, uint8_t out[16]);
void cmd_sha256_init(struct cmd_sha256 *c);
void cmd_sha256_update(struct cmd_sha256 *c, const void *data, size_t n);
void cmd_sha256_final(struct cmd_sha256 *c, uint8_t out[32]);
void cmd_pbkdf2_sha256(const void *password, size_t password_len, const void *salt,
                       size_t salt_len, unsigned rounds, uint8_t *out, size_t out_len);
/* The whole program md5sum / sha256sum. */
int cmd_sum_main(int argc, char **argv, bool sha256, const char *help);

/* --- accounts (accounts.c) ------------------------------------------------------------------- */
extern const char *cmd_config_dir;      /* "/System/Config"; tests change it */
#define CMD_NAME_MAX 32
struct cmd_user {
    char name[CMD_NAME_MAX + 1];
    uid_t uid;
    gid_t gid;
    char full_name[96], home[160], shell[96];
};
struct cmd_group {
    char name[CMD_NAME_MAX + 1];
    gid_t gid;
    char members[512];                  /* "a,b,c" */
};
/* Iterate with f = cmd_config_open("passwd" | "group"). */
FILE *cmd_config_open(const char *file);
bool cmd_user_next(FILE *f, struct cmd_user *u);
bool cmd_group_next(FILE *f, struct cmd_group *g);
bool cmd_user_find(const char *name, struct cmd_user *u);
bool cmd_user_by_id(uid_t uid, struct cmd_user *u);
bool cmd_group_find(const char *name, struct cmd_group *g);
bool cmd_group_by_id(gid_t gid, struct cmd_group *g);
bool cmd_member_of(const struct cmd_group *g, const char *user);
const char *cmd_uid_name(uid_t uid);    /* name or number, cached */
const char *cmd_gid_name(gid_t gid);
int cmd_groups_of(const struct cmd_user *u, gid_t *out, int max);
bool cmd_is_wheel(uid_t uid);           /* root, or member of group 0 */
bool cmd_valid_account_name(const char *name);
/* Replaces, adds (old line missing) or deletes (line == NULL) the record
 * whose first field is `key`; atomic, serialised by a lock file. */
bool cmd_config_update(const char *file, const char *key, const char *line);
/* Full line of the record, or false. */
bool cmd_config_record(const char *file, const char *key, char *out, size_t size);
/* "$pbkdf2-sha256$rounds$salt$hash", as written by Python's passlib. */
bool cmd_password_hash(const char *password, char *out, size_t size);
bool cmd_password_matches(const char *password, const char *hash);
/* Checks shadow; accounts with "!" or "*" never match.  Needs root. */
bool cmd_password_check(const char *user, const char *password);
bool cmd_password_set(const char *user, const char *password);
/* Reads a line without echo from the terminal; false at end or Ctrl-C. */
bool cmd_read_password(const char *prompt, char *out, size_t size);
/* Switches the process to the user (groups, gid, uid) and sets USER, HOME,
 * SHELL, PATH.  Root only. */
bool cmd_become(const struct cmd_user *u, bool clean_environment);
/* Makes a missing home directory: skel, Desktop, Documents, ... */
bool cmd_create_home(const struct cmd_user *u, const char *home);

/* --- mount options and fstab (mounts.c) --------------------------------------------------------- */
/* Splits "ro,nosuid,size=1M" into MS_* flags and the rest; "defaults",
 * "auto" and "noauto" mean nothing here. */
void cmd_mount_options(const char *text, uint32_t *flags, struct cbuf *rest);
struct cmd_fstab {
    char source[128], target[128], fstype[32], options[128];
};
bool cmd_fstab_next(FILE *f, struct cmd_fstab *entry);

#ifdef __cplusplus
}
#undef _Noreturn
#endif
#endif
