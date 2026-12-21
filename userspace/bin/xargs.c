/* xargs - run commands with arguments from the input. */
#include <cmd.h>
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static const char help[] =
    "Usage: xargs [-0rt] [-n N] [-I TEXT] [-d CHAR] [command [argument...]]\n"
    "Read words from the input and run the command (default: echo) with them.\n\n"
    "  -n N     at most N words for each run\n"
    "  -I TEXT  run once for each line; TEXT in the arguments is replaced by it\n"
    "  -0       words end with a zero byte (find -print0), no quoting\n"
    "  -d CHAR  words end with CHAR\n"
    "  -r       do nothing if there are no words\n"
    "  -t       print each command before running it\n\n"
    "Exit status: 123 if a command failed, 127 if it was not found.\n";

static bool trace;
static int separator = -1;

/* Words with quotes and backslashes; false at the end of input. */
static bool read_word(struct cbuf *w, bool whole_line)
{
    int c = getchar();
    cbuf_reset(w);
    if (separator >= 0) {
        if (c == EOF) return false;
        for (; c != EOF && c != separator; c = getchar()) cbuf_putc(w, (char)c);
        return true;
    }
    while (c != EOF && isspace(c)) c = getchar();
    if (c == EOF) return false;
    for (int quote = 0;; c = getchar()) {
        if (c == EOF || (quote && c == '\n')) {
            if (quote) cmd_diex(1, "missing %c in the input", quote);
            return true;
        }
        if (quote) {
            if (c == quote) quote = 0;
            else cbuf_putc(w, (char)c);
        } else if (c == '\'' || c == '"') quote = c;
        else if (c == '\\') {
            if ((c = getchar()) == EOF) return true;
            cbuf_putc(w, (char)c);
        } else if (whole_line ? c == '\n' : isspace(c)) return true;
        else cbuf_putc(w, (char)c);
    }
}

static void run(char **argv)
{
    int status;
    if (trace) {
        for (char **a = argv; *a; a++) fprintf(stderr, "%s%s", a == argv ? "" : " ", *a);
        fputc('\n', stderr);
    }
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) cmd_die(1, "cannot fork");
    if (pid == 0) {
        execvp(argv[0], argv);
        cmd_err("%s", argv[0]);
        _exit(errno == ENOENT ? 127 : 126);
    }
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    if (code == 126 || code == 127) exit(code);
    if (code == 255 || code > 128) cmd_diex(code == 255 ? 124 : 125, "%s: stopped", argv[0]);
    if (code) cmd_status = 123;
}

static char *replace(const char *text, const char *what, const char *by)
{
    struct cbuf b = {0};
    const char *hit;
    cbuf_reset(&b);
    for (; (hit = strstr(text, what)); text = hit + strlen(what)) cbuf_add(&b, text, hit - text), cbuf_str(&b, by);
    cbuf_str(&b, text);
    return b.s;
}

int main(int argc, char **argv)
{
    int c;
    long long most = 5000;
    bool skip_empty = false, ran = false;
    const char *marker = NULL;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "+0rtn:I:d:", "null:0 no-run-if-empty:r verbose:t max-args:n delimiter:d")) != -1) {
        if (c == '0') separator = 0;
        if (c == 'r') skip_empty = true;
        if (c == 't') trace = true;
        if (c == 'n' && !cmd_number(cmd_optarg, 1, 5000, &most)) cmd_usage("-n needs a number from 1 to 5000");
        if (c == 'I') marker = cmd_optarg;
        if (c == 'd')
            separator = !strcmp(cmd_optarg, "\\n") ? '\n' : !strcmp(cmd_optarg, "\\t") ? '\t'
                                                                                 : (unsigned char)*cmd_optarg;
    }
    static char *echo[] = {"echo", NULL};
    char **base = cmd_optind < argc ? argv + cmd_optind : echo;
    int fixed = cmd_optind < argc ? argc - cmd_optind : 1;
    char **words = cmd_alloc((fixed + most + 1) * sizeof(*words));
    memcpy(words, base, fixed * sizeof(*words));
    struct cbuf w = {0};
    if (marker && !*marker) cmd_usage("-I needs a text");
    if (marker) {
        while (read_word(&w, true)) {
            for (int i = 0; i < fixed; i++) words[i] = replace(base[i], marker, w.s);
            words[fixed] = NULL;
            run(words);
            for (int i = 0; i < fixed; i++) free(words[i]);
        }
        return cmd_finish() ? cmd_status : 0;
    }
    int n = 0;
    size_t bytes = 0;
    for (bool more = true; more;) {
        more = read_word(&w, false);
        if (more) {
            words[fixed + n++] = cmd_strdup(w.s);
            bytes += w.n + 1 + sizeof(char *);
        }
        if ((more && n < most && bytes < 60000) || (!n && (ran || skip_empty))) continue;
        words[fixed + n] = NULL;
        run(words);
        ran = true;
        while (n > 0) free(words[fixed + --n]);
        bytes = 0;
    }
    return cmd_finish() ? cmd_status : 0;
}
