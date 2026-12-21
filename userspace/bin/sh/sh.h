/* MiniOS shell: internal interfaces.
 *
 * text -> parse.c -> tree of struct node -> exec.c, which asks expand.c to
 * turn raw words into arguments.  Words keep their source text, quotes
 * included; the scanner functions in parse.c find their ends for both. */
#ifndef SH_H
#define SH_H

#include <cmd.h>
#include <signal.h>
#include <sys/types.h>

/* --- arena: all memory of one parsed command -------------------------------- */
struct arena {
    struct chunk *chunks;
    int refs;                   /* functions keep the tree they came from */
};
struct arena *arena_new(void);
void arena_unref(struct arena *a);
void *arena_alloc(struct arena *a, size_t size);
char *arena_text(struct arena *a, const char *s, size_t n);

/* --- syntax tree ---------------------------------------------------------------- */
enum node_type {
    N_CMD, N_PIPE, N_NOT, N_AND, N_OR, N_LIST, N_SUBSHELL, N_GROUP, N_IF, N_WHILE,
    N_UNTIL, N_FOR, N_CASE, N_FUNC
};
struct word {
    struct word *next;
    const char *text;           /* raw source */
};
enum redir_type { R_IN, R_OUT, R_APPEND, R_RDWR, R_CLOBBER, R_DUPIN, R_DUPOUT, R_HERE };
struct redir {
    struct redir *next;
    enum redir_type type;
    int fd;
    const char *word;           /* target, or the body of a here-document */
    bool literal;               /* here-document with a quoted delimiter */
};
struct case_item {
    struct case_item *next;
    struct word *patterns;
    struct node *body;
};
struct node {
    enum node_type type;
    int line;
    bool background;            /* list item ended with & */
    struct node *next;          /* in N_LIST and N_PIPE */
    struct node *a, *b, *c;     /* children; if: condition, then, else */
    struct word *assigns, *words;
    struct redir *redirs;
    struct case_item *items;
    const char *name;           /* for: variable; case: word; function: name */
    const char *text;           /* source, for job listings */
};

/* --- parser --------------------------------------------------------------------------- */
struct parser {
    const char *s;              /* text; `buf` owns it unless borrowed */
    size_t len, pos;
    struct cbuf buf;
    bool (*more)(struct parser *);      /* append a line; NULL: text is complete */
    int line;
    bool nested;                /* inside $( ): no aliases, ends at ')' */
    bool eof;                   /* nothing more to parse */
    bool incomplete;            /* the text ended inside a construct */
    char error[160];
    /* private: current token */
    int token;
    size_t start, end, prev_end;
    bool peeked;
    int depth;
    struct arena *arena;
    struct redir *here[16];     /* here-documents whose body follows */
    const char *here_end[16];
    bool here_strip[16];
    int here_count;
    struct { const char *name; size_t end; } alias[16];
    int alias_count;
    size_t alias_next;          /* a word starting here may be an alias, too */
    void *context;              /* for more() */
};
/* Parses up to the end of a line.  NULL with eof, with error text, or for an
 * empty line.  The tree lives in *arena (caller unrefs). */
struct node *parse_command(struct parser *p, struct arena **arena);
void parser_init(struct parser *p, const char *text, size_t len);
void parser_free(struct parser *p);
/* Forgets text already executed (long-running interactive input). */
void parser_trim(struct parser *p);
/* `s` is after "$(".  Returns the position after ')' and the tree. */
const char *parse_substitution(const char *s, const char *end, struct arena *a,
                               struct node **out, char *error, bool *incomplete);

/* Scanners: from the opening character to just after the construct, or NULL
 * when the text ends too early or is wrong (scan_error set). */
extern const char *scan_error;
const char *scan_word(const char *s, const char *end);
const char *scan_dquote(const char *s, const char *end);
const char *scan_dollar(const char *s, const char *end, bool quoted);
const char *scan_backquote(const char *s, const char *end);
const char *scan_arith(const char *s, const char *end);  /* "$((" or NULL */
bool is_name_start(int c);
bool is_name_char(int c);
size_t name_length(const char *s, const char *end);     /* 0: not a name */
struct brace {                  /* ${...} taken apart */
    const char *name;
    size_t name_len;
    bool length;                /* ${#name} */
    bool colon;
    char op;                    /* 0 - = ? + # % ; '#' and '%' may be doubled */
    bool twice;
    const char *word;           /* after the operator */
};
bool split_brace(const char *s, const char *end, struct brace *b);
bool word_is_assignment(const char *text);

/* --- shell state -------------------------------------------------------------------------- */
enum unwind { UW_NONE, UW_BREAK, UW_CONTINUE, UW_RETURN, UW_EXIT, UW_ABORT };
struct shell {
    int status;                 /* $? */
    enum unwind unwind;         /* leaving loops, functions or the shell */
    int unwind_count;
    bool interactive, monitor, login;
    bool opt_a, opt_C, opt_e, opt_f, opt_n, opt_u, opt_v, opt_x, pipefail;
    int tested;                 /* > 0: a failure does not trigger set -e */
    int loops, functions, subshell;
    char *name;                 /* $0 */
    char **args;                /* positional parameters, owned */
    int nargs;
    pid_t pid, last_bg;         /* $$, $! */
    int line;
    int subst_status;           /* of the last command substitution, or -1 */
    volatile sig_atomic_t interrupted, pending;
    bool exiting;
    char self[256];             /* path of this program */
};
extern struct shell sh;
extern struct arena *sh_arena;         /* of the command being executed */
void sh_error(const char *fmt, ...) CMD_PRINTF(1, 2);
/* Error in the shell itself: ends scripts, aborts the interactive command. */
void sh_fail(int status, const char *fmt, ...) CMD_PRINTF(2, 3);
int run_text(const char *text, size_t len);     /* eval, traps, -c */
int run_file(const char *path, bool required);  /* source */
void set_args(char **args, int n);              /* copies */
_Noreturn void sh_exit(int status);

/* --- variables (vars.c) --------------------------------------------------------------------- */
#define V_EXPORT 1
#define V_READONLY 2
const char *var_get(const char *name);
const char *var_get_n(const char *name, size_t n);
bool var_set(const char *name, const char *value, unsigned add_flags);  /* false: read-only */
bool var_assign(const char *text, unsigned add_flags);          /* "x=1"; value as is */
bool var_unset(const char *name);
void var_flags(const char *name, unsigned add_flags);
char **var_environment(void);           /* for execve; rebuilt on each call */
void var_print(unsigned flags, const char *prefix);
void var_import(char **env);
void var_complete(const char *prefix, void (*add)(const char *));
size_t var_mark(void);                  /* temporary scope: */
void var_save(const char *name);        /* remembers the current value */
void var_restore(size_t mark);
struct function {
    struct function *next;
    char *name;
    struct node *body;
    struct arena *arena;
};
struct function *function_find(const char *name);
void function_define(const char *name, struct node *body, struct arena *arena);
bool function_unset(const char *name);
struct alias {
    struct alias *next;
    char *name, *value;
};
struct alias *alias_find(const char *name, size_t n);
extern struct alias *aliases;
extern struct function *functions;
void alias_set(const char *name, const char *value);
bool alias_unset(const char *name);
void print_quoted(const char *s);       /* so that the shell can read it back */

/* --- expansion (expand.c) --------------------------------------------------------------------- */
struct fields {
    char **v;                   /* NULL terminated */
    int n, cap;
};
void fields_add(struct fields *f, char *text);  /* takes ownership */
void fields_free(struct fields *f);
bool expand_word(const char *raw, struct fields *out);  /* splits and globs */
char *expand_single(const char *raw, bool assignment);  /* no splitting; NULL on error */
char *expand_pattern(const char *raw);          /* quoted characters escaped */
char *expand_here(const char *body);
char *expand_prompt(const char *text);
void glob_expand(const char *pattern, struct fields *out);
bool arith_eval(const char *text, long long *result);
char *home_of(const char *user, size_t n);      /* allocated or NULL */

/* --- execution (exec.c) ------------------------------------------------------------------------- */
#define EX_EXIT 1               /* the process ends afterwards: no fork needed */
int exec_node(struct node *n, int flags);
void enter_subshell(void);              /* in a freshly forked child */
char *find_command(const char *name, const char *path);         /* allocated or NULL */
void close_saved_redirs(void);

/* --- jobs and signals (jobs.c) --------------------------------------------------------------------- */
struct job;
void jobs_init(void);
void jobs_enable(bool on);              /* job control */
struct job *job_new(const char *text);
/* fork() that puts the child into the job; job may be NULL. */
pid_t job_fork(struct job *j, bool foreground);
int job_wait(struct job *j);            /* foreground */
void job_background(struct job *j);
void jobs_notify(void);                 /* before a prompt */
void jobs_forget(void);                 /* in a subshell */
int jobs_stopped(void);
int builtin_jobs(int argc, char **argv);
int builtin_fg(int argc, char **argv);
int builtin_bg(int argc, char **argv);
int builtin_wait(int argc, char **argv);
int builtin_kill(int argc, char **argv);
int builtin_trap(int argc, char **argv);
int wait_pid(pid_t pid);                /* a helper child; returns its status */
void signals_init(void);
void signals_for_child(void);           /* before exec */
void signals_subshell(void);
void traps_run(void);
bool traps_active(void);                /* any action set? */
void trap_exit(void);

/* --- builtins (builtin.c) ----------------------------------------------------------------------------- */
#define B_SPECIAL 1             /* POSIX special builtin */
#define B_DECLARE 2             /* arguments like x=1 expand as assignments */
struct builtin {
    const char *name;
    int (*run)(int argc, char **argv);
    unsigned flags;
    const char *help;
};
extern const struct builtin builtins[];
const struct builtin *builtin_find(const char *name);
int builtin_help(int argc, char **argv);
extern const struct command_info { const char *group, *name, *text; } command_table[];
int builtin_exec(int argc, char **argv);        /* exec.c */
int builtin_command(int argc, char **argv);     /* exec.c */
int parse_options(int argc, char **argv, bool *stop, bool startup);     /* set and sh */
void print_options(void);

/* --- interactive input (line.c, history.c, complete.c) ---------------------------------------------- */
bool line_read(const char *prompt, struct cbuf *line);  /* false at Ctrl-D */
extern volatile sig_atomic_t line_resized;
void history_load(void);
void history_add(const char *text, size_t n);     /* a command as typed */
int history_count(void);
const char *history_get(int index);     /* 0 = oldest */
int builtin_history(int argc, char **argv);
/* Candidates for the word that ends at `cursor`; *start is where it begins. */
struct candidate {
    char *text;                 /* complete replacement, already quoted */
    char *label;                /* what a listing shows */
};
int complete_line(const char *line, size_t cursor, size_t *start, struct candidate **out);

#endif
