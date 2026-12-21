/* Scanner and recursive-descent parser of the shell language. */
#include "sh.h"
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_DEPTH = 200 };       /* nesting: protects the C stack */

/* --- arena --------------------------------------------------------------------- */
struct chunk {
    struct chunk *next;
    size_t used, size;
    _Alignas(16) char data[];
};

struct arena *arena_new(void)
{
    struct arena *a = cmd_alloc(sizeof(*a));
    a->refs = 1;
    return a;
}

void arena_unref(struct arena *a)
{
    if (!a || --a->refs) return;
    for (struct chunk *c = a->chunks, *next; c; c = next) {
        next = c->next;
        free(c);
    }
    free(a);
}

void *arena_alloc(struct arena *a, size_t size)
{
    size = (size + 15) & ~(size_t)15;
    if (!a->chunks || a->chunks->size - a->chunks->used < size) {
        size_t room = size > 2000 ? size : 2000;
        struct chunk *c = cmd_alloc(sizeof(*c) + room);
        c->size = room;
        c->next = a->chunks;
        a->chunks = c;
    }
    void *p = a->chunks->data + a->chunks->used;
    a->chunks->used += size;
    return p;
}

char *arena_text(struct arena *a, const char *s, size_t n)
{
    char *p = arena_alloc(a, n + 1);
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

/* --- scanners -------------------------------------------------------------------------- */
const char *scan_error;
static int scan_depth;

bool is_name_start(int c) { return isalpha((unsigned char)c) || c == '_'; }
bool is_name_char(int c) { return isalnum((unsigned char)c) || c == '_'; }

size_t name_length(const char *s, const char *end)
{
    size_t n = 0;
    if (s >= end || !is_name_start(*s)) return 0;
    while (s + n < end && is_name_char(s[n])) n++;
    return n;
}

bool word_is_assignment(const char *text)
{
    size_t n = name_length(text, text + strlen(text));
    return n && text[n] == '=';
}

const char *scan_backquote(const char *s, const char *end)
{
    for (s++; s < end; s++) {
        if (*s == '`') return s + 1;
        if (*s == '\\') s++;
    }
    return NULL;
}

const char *scan_dquote(const char *s, const char *end)
{
    for (s++; s < end;) {
        if (*s == '"') return s + 1;
        if (*s == '\\') s += 2;
        else if (*s == '`') s = scan_backquote(s, end);
        else if (*s == '$') s = scan_dollar(s, end, true);
        else s++;
        if (!s) return NULL;
    }
    return NULL;
}

bool split_brace(const char *s, const char *end, struct brace *b)
{
    *b = (struct brace){0};
    /* "${#x}" is a length, but "${#}", "${#-x}" are about the parameter #. */
    if (s + 1 < end && *s == '#' && s[1] != '}' &&
        (is_name_char(s[1]) || strchr("@*?$!-#", s[1]))) {
        size_t n = is_name_start(s[1]) ? name_length(s + 1, end) : 1;
        if (isdigit((unsigned char)s[1])) while (s + 1 + n < end && isdigit((unsigned char)s[1 + n])) n++;
        if (s + 1 + n < end && s[1 + n] == '}') {
            b->length = true;
            b->name = s + 1;
            b->name_len = n;
            b->word = s + 1 + n;
            return true;
        }
    }
    b->name = s;
    if (s >= end) return false;
    if (is_name_start(*s)) b->name_len = name_length(s, end);
    else if (isdigit((unsigned char)*s)) while (s + b->name_len < end && isdigit((unsigned char)s[b->name_len])) b->name_len++;
    else if (*s && strchr("@*#?$!-", *s)) b->name_len = 1;
    else return false;
    s += b->name_len;
    if (s < end && *s == ':') b->colon = true, s++;
    if (s < end && *s && strchr("-=?+", *s)) b->op = *s++;
    else if (s < end && !b->colon && (*s == '#' || *s == '%')) {
        b->op = *s++;
        if (s < end && *s == b->op) b->twice = true, s++;
    }
    b->word = s;
    return !b->colon || b->op;
}

static const char *scan_brace(const char *s, const char *end, bool quoted)
{
    struct brace b;
    const char *p = s + 2;
    /* Quotes in ${x#pattern} work as outside, even between double quotes. */
    if (split_brace(p, end, &b)) {
        p = b.word;
        if (b.op == '#' || b.op == '%') quoted = false;
    }
    while (p < end) {
        if (*p == '}') return p + 1;
        if (*p == '\\') p += 2;
        else if (*p == '\'' && !quoted) {
            p = memchr(p + 1, '\'', end - p - 1);
            if (p) p++;
        } else if (*p == '"') p = scan_dquote(p, end);
        else if (*p == '`') p = scan_backquote(p, end);
        else if (*p == '$') p = scan_dollar(p, end, quoted);
        else p++;
        if (!p) return NULL;
    }
    return NULL;
}

const char *scan_arith(const char *s, const char *end)
{
    int depth = 0;
    for (const char *p = s + 3; p < end;) {
        if (*p == '(') depth++, p++;
        else if (*p == ')') {
            if (depth == 0) return p + 1 < end && p[1] == ')' ? p + 2 : NULL;
            depth--, p++;
        } else if (*p == '\\') p += 2;
        else if (*p == '\'' || *p == ';') return NULL;  /* a command after all */
        else if (*p == '"') p = scan_dquote(p, end);
        else if (*p == '`') p = scan_backquote(p, end);
        else if (*p == '$') p = scan_dollar(p, end, true);
        else p++;
        if (!p) return NULL;
    }
    return NULL;
}

const char *scan_dollar(const char *s, const char *end, bool quoted)
{
    const char *r = NULL;
    if (s + 1 >= end) return s + 1;
    if (s[1] != '(' && s[1] != '{' && !(s[1] == '\'' && !quoted)) return s + 1;
    if (s[1] == '\'') {                 /* $'...' */
        for (s += 2; s < end; s++) {
            if (*s == '\'') return s + 1;
            if (*s == '\\') s++;
        }
        return NULL;
    }
    if (scan_depth >= MAX_DEPTH) return scan_error = "nested too deeply", NULL;
    scan_depth++;
    if (s[1] == '{') {
        r = scan_brace(s, end, quoted);
    } else if (s + 2 < end && s[2] == '(' && (r = scan_arith(s, end))) {
        /* $(( )) */
    } else {
        static char error[160];
        bool incomplete = false;
        struct arena *a = arena_new();
        struct node *tree;
        r = parse_substitution(s + 2, end, a, &tree, error, &incomplete);
        if (!r && !incomplete) scan_error = error;
        arena_unref(a);
    }
    scan_depth--;
    return r;
}

const char *scan_word(const char *s, const char *end)
{
    while (s < end) {
        switch (*s) {
        case ' ': case '\t': case '\n': case ';': case '&': case '|':
        case '<': case '>': case '(': case ')':
            return s;
        case '\\':
            if (s + 1 >= end) return NULL;
            s += 2;
            break;
        case '\'':
            s = memchr(s + 1, '\'', end - s - 1);
            if (!s) return NULL;
            s++;
            break;
        case '"': s = scan_dquote(s, end); break;
        case '`': s = scan_backquote(s, end); break;
        case '$': s = scan_dollar(s, end, false); break;
        default: s++;
        }
        if (!s || s > end) return NULL;
    }
    return s;
}

/* --- tokens ---------------------------------------------------------------------------------- */
enum {
    T_EOF, T_NEWLINE, T_WORD, T_NUMBER, T_AND, T_OR, T_DSEMI, T_DLESS, T_DLESSDASH, T_DGREAT,
    T_LESSAND, T_GREATAND, T_LESSGREAT, T_CLOBBER,      /* others are the character */
};

static void set_error(struct parser *p, const char *fmt, ...) CMD_PRINTF(2, 3);
static void set_error(struct parser *p, const char *fmt, ...)
{
    if (p->error[0]) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(p->error, sizeof(p->error), fmt, ap);
    va_end(ap);
}

static bool refill(struct parser *p)
{
    if (!p->more || !p->more(p)) return false;
    p->s = p->buf.s;
    p->len = p->buf.n;
    return true;
}

/* Reads the bodies of pending here-documents; pos is after the newline. */
static void read_here_documents(struct parser *p)
{
    for (int i = 0; i < p->here_count; i++) {
        struct redir *r = p->here[i];
        struct cbuf body = {0};
        size_t end_len = strlen(p->here_end[i]);
        bool found = false;
        cbuf_reset(&body);
        while (!found) {
            if (p->pos >= p->len && !refill(p)) break;
            const char *line = p->s + p->pos, *nl = memchr(line, '\n', p->len - p->pos);
            size_t n = nl ? (size_t)(nl - line) : p->len - p->pos;
            p->pos += n + (nl != NULL);
            p->line++;
            if (p->here_strip[i]) while (n && *line == '\t') line++, n--;
            if (n == end_len && !memcmp(line, p->here_end[i], n)) found = true;
            else {
                cbuf_add(&body, line, n);
                cbuf_putc(&body, '\n');
            }
        }
        if (!found && p->nested) p->incomplete = true;
        r->word = arena_text(p->arena, body.s, body.n);
        cbuf_free(&body);
    }
    p->here_count = 0;
}

/* Finds the next token without consuming it. */
static int peek(struct parser *p)
{
    if (p->peeked) return p->token;
    p->peeked = true;
    if (p->error[0]) return p->token = T_EOF;
    for (;;) {                                          /* blanks, comments */
        if (p->pos >= p->len) {
            p->start = p->end = p->pos;
            if (!refill(p)) return p->token = T_EOF;
            continue;
        }
        char c = p->s[p->pos];
        if (c == ' ' || c == '\t') p->pos++;
        else if (c == '\\' && p->pos + 1 < p->len && p->s[p->pos + 1] == '\n') p->pos += 2, p->line++;
        else if (c == '\\' && p->pos + 1 >= p->len && refill(p)) continue;
        else if (c == '#') while (p->pos < p->len && p->s[p->pos] != '\n') p->pos++;
        else break;
    }
    size_t at = p->start = p->pos;
    char c = p->s[at], next = at + 1 < p->len ? p->s[at + 1] : 0;
    int token = 0, n = 1;
    switch (c) {
    case '\n': token = T_NEWLINE; break;
    case '&': if (next == '&') token = T_AND, n = 2; else token = c; break;
    case '|': if (next == '|') token = T_OR, n = 2; else token = c; break;
    case ';': if (next == ';') token = T_DSEMI, n = 2; else token = c; break;
    case '(': case ')': token = c; break;
    case '<':
        if (next == '<') {
            token = T_DLESS, n = 2;
            if (at + 2 < p->len && p->s[at + 2] == '-') token = T_DLESSDASH, n = 3;
        } else if (next == '&') token = T_LESSAND, n = 2;
        else if (next == '>') token = T_LESSGREAT, n = 2;
        else token = c;
        break;
    case '>':
        if (next == '>') token = T_DGREAT, n = 2;
        else if (next == '&') token = T_GREATAND, n = 2;
        else if (next == '|') token = T_CLOBBER, n = 2;
        else token = c;
        break;
    }
    if (token) {
        p->end = at + n;
        return p->token = token;
    }
    const char *end;
    for (;;) {
        scan_error = NULL;
        end = scan_word(p->s + at, p->s + p->len);
        /* A word that ends with the text after a "\\\n" goes on in the next line. */
        if (end && end == p->s + p->len && end[-1] == '\n' && refill(p)) continue;
        if (end) break;
        if (scan_error) {
            set_error(p, "%s", scan_error);
            return p->token = T_EOF;
        }
        if (!refill(p)) {
            p->incomplete = true;
            set_error(p, "syntax error: unterminated quoted string or substitution");
            return p->token = T_EOF;
        }
    }
    p->end = end - p->s;
    token = T_WORD;
    if (p->end < p->len && (*end == '<' || *end == '>')) {
        size_t digits = 0;
        while (isdigit((unsigned char)p->s[at + digits])) digits++;
        if (digits == p->end - at && digits < 4) token = T_NUMBER;
    }
    return p->token = token;
}

static void advance(struct parser *p)
{
    peek(p);
    if (p->token == T_EOF) return;
    for (size_t i = p->pos; i < p->end; i++) p->line += p->s[i] == '\n';
    p->prev_end = p->pos = p->end;
    p->peeked = false;
    if (p->token == T_NEWLINE && p->here_count) read_here_documents(p);
}

static bool word_is(struct parser *p, const char *text)
{
    size_t n = strlen(text);
    return peek(p) == T_WORD && p->end - p->start == n && !memcmp(p->s + p->start, text, n);
}

static bool accept_word(struct parser *p, const char *text)
{
    if (!word_is(p, text)) return false;
    advance(p);
    return true;
}

static void unexpected(struct parser *p)
{
    int t = peek(p);
    if (t == T_EOF) {
        p->incomplete = true;
        set_error(p, "syntax error: unexpected end of input");
    } else if (t == T_NEWLINE) {
        set_error(p, "syntax error: unexpected newline");
    } else {
        int n = (int)(p->end - p->start);
        set_error(p, "syntax error: unexpected \"%.*s\"", n > 60 ? 60 : n, p->s + p->start);
    }
}

static void expect_word(struct parser *p, const char *text)
{
    if (!p->error[0] && !accept_word(p, text)) unexpected(p);
}

static void skip_newlines(struct parser *p)
{
    while (peek(p) == T_NEWLINE) advance(p);
}

/* Replaces an alias in command position by its text. */
static bool try_alias(struct parser *p)
{
    if (p->nested || !aliases || peek(p) != T_WORD) return false;
    while (p->alias_count && p->alias[p->alias_count - 1].end < p->start) p->alias_count--;
    struct alias *a = alias_find(p->s + p->start, p->end - p->start);
    if (!a || p->alias_count == (int)CMD_COUNT(p->alias)) return false;
    for (int i = 0; i < p->alias_count; i++)
        if (!strcmp(p->alias[i].name, a->name)) return false;
    size_t old = p->end - p->start, new = strlen(a->value);
    struct cbuf text = {0};
    cbuf_add(&text, p->s, p->start);
    cbuf_add(&text, a->value, new);
    /* The blank keeps the text apart and ends the "being replaced" range. */
    cbuf_putc(&text, ' ');
    cbuf_add(&text, p->s + p->end, p->len - p->end);
    cbuf_free(&p->buf);
    p->buf = text;
    p->s = text.s;
    p->len = text.n;
    for (int i = 0; i < p->alias_count; i++) p->alias[i].end += new + 1 - old;
    p->alias[p->alias_count].name = a->name;
    p->alias[p->alias_count++].end = p->start + new;
    /* After an alias ending in a blank the next word is looked up as well. */
    p->alias_next = new && isblank((unsigned char)a->value[new - 1]) ? p->start + new : 0;
    p->pos = p->start;
    p->peeked = false;
    return true;
}

/* --- grammar ------------------------------------------------------------------------------------ */
static struct node *parse_list(struct parser *p, bool compound);
static struct node *parse_and_or(struct parser *p);

static struct node *new_node(struct parser *p, enum node_type type)
{
    struct node *n = arena_alloc(p->arena, sizeof(*n));
    n->type = type;
    n->line = p->line;
    return n;
}

static char *token_text(struct parser *p)
{
    return arena_text(p->arena, p->s + p->start, p->end - p->start);
}

/* Removes quotes from a here-document delimiter or function name. */
static char *unquote(char *text, bool *had_quotes)
{
    char *out = text, quote = 0;
    *had_quotes = false;
    for (char *s = text; *s; s++) {
        if (quote ? *s == quote : *s == '\'' || *s == '"') {
            quote = quote ? 0 : *s;
            *had_quotes = true;
        } else if (*s == '\\' && quote != '\'' && s[1]) {
            *had_quotes = true;
            *out++ = *++s;
        } else {
            *out++ = *s;
        }
    }
    *out = 0;
    return text;
}

static bool parse_redirection(struct parser *p, struct redir ***tail)
{
    int fd = -1, t = peek(p);
    if (t == T_NUMBER) {
        fd = atoi(p->s + p->start);
        advance(p);
        t = peek(p);
    }
    enum redir_type type;
    switch (t) {
    case '<': type = R_IN; break;
    case '>': type = R_OUT; break;
    case T_DGREAT: type = R_APPEND; break;
    case T_LESSGREAT: type = R_RDWR; break;
    case T_CLOBBER: type = R_CLOBBER; break;
    case T_LESSAND: type = R_DUPIN; break;
    case T_GREATAND: type = R_DUPOUT; break;
    case T_DLESS: case T_DLESSDASH: type = R_HERE; break;
    default: return false;
    }
    struct redir *r = arena_alloc(p->arena, sizeof(*r));
    r->type = type;
    r->fd = fd >= 0 ? fd : type == R_IN || type == R_RDWR || type == R_DUPIN || type == R_HERE ? 0 : 1;
    advance(p);
    if (peek(p) != T_WORD && p->token != T_NUMBER) {
        unexpected(p);
        return true;
    }
    if (type == R_HERE) {
        if (p->here_count == (int)CMD_COUNT(p->here)) {
            set_error(p, "syntax error: too many here-documents");
            return true;
        }
        int i = p->here_count++;
        p->here[i] = r;
        p->here_end[i] = unquote(token_text(p), &r->literal);
        p->here_strip[i] = t == T_DLESSDASH;
        r->word = "";
    } else {
        r->word = token_text(p);
    }
    advance(p);
    **tail = r;
    *tail = &r->next;
    return true;
}

static void add_word(struct parser *p, struct word ***tail)
{
    struct word *w = arena_alloc(p->arena, sizeof(*w));
    w->text = token_text(p);
    advance(p);
    **tail = w;
    *tail = &w->next;
}

/* "then", "}" and so on: they end a list instead of starting a command. */
static bool at_closing_word(struct parser *p)
{
    static const char *const words[] = {"then", "else", "elif", "fi", "do", "done", "esac", "}"};
    if (peek(p) != T_WORD) return false;
    for (size_t i = 0; i < CMD_COUNT(words); i++)
        if (word_is(p, words[i])) return true;
    return false;
}

static struct node *required_list(struct parser *p)
{
    struct node *n = parse_list(p, true);
    if (!n && !p->error[0]) unexpected(p);
    return n;
}

static struct node *parse_if(struct parser *p)
{
    struct node *n = new_node(p, N_IF);
    advance(p);
    n->a = required_list(p);
    expect_word(p, "then");
    n->b = required_list(p);
    if (word_is(p, "elif")) n->c = parse_if(p);
    else {
        if (accept_word(p, "else")) n->c = required_list(p);
        expect_word(p, "fi");
    }
    return n;
}

static struct node *parse_do_group(struct parser *p)
{
    expect_word(p, "do");
    struct node *body = required_list(p);
    expect_word(p, "done");
    return body;
}

static struct node *parse_for(struct parser *p)
{
    struct node *n = new_node(p, N_FOR);
    advance(p);
    if (peek(p) != T_WORD || name_length(p->s + p->start, p->s + p->end) != p->end - p->start) {
        unexpected(p);
        return n;
    }
    n->name = token_text(p);
    advance(p);
    if (peek(p) == ';') advance(p);
    skip_newlines(p);
    if (accept_word(p, "in")) {
        struct word **tail = &n->words;
        while (peek(p) == T_WORD || p->token == T_NUMBER) add_word(p, &tail);
        if (peek(p) != ';' && p->token != T_NEWLINE) unexpected(p);
        else advance(p);
        skip_newlines(p);
    } else {
        struct word *w = arena_alloc(p->arena, sizeof(*w));
        w->text = "\"$@\"";
        n->words = w;
    }
    n->a = parse_do_group(p);
    return n;
}

static struct node *parse_case(struct parser *p)
{
    struct node *n = new_node(p, N_CASE);
    struct case_item **tail = &n->items;
    advance(p);
    if (peek(p) != T_WORD) {
        unexpected(p);
        return n;
    }
    n->name = token_text(p);
    advance(p);
    skip_newlines(p);
    expect_word(p, "in");
    skip_newlines(p);
    while (!p->error[0] && !word_is(p, "esac")) {
        struct case_item *item = arena_alloc(p->arena, sizeof(*item));
        struct word **patterns = &item->patterns;
        if (peek(p) == '(') advance(p);
        for (;;) {
            if (peek(p) != T_WORD) {
                unexpected(p);
                return n;
            }
            add_word(p, &patterns);
            if (peek(p) != '|') break;
            advance(p);
        }
        if (peek(p) != ')') {
            unexpected(p);
            return n;
        }
        advance(p);
        item->body = parse_list(p, true);
        *tail = item;
        tail = &item->next;
        if (peek(p) == T_DSEMI) advance(p);
        else if (!word_is(p, "esac")) unexpected(p);
        skip_newlines(p);
    }
    expect_word(p, "esac");
    return n;
}

static struct node *parse_compound(struct parser *p)
{
    struct node *n = NULL;
    if (peek(p) == '(') {
        n = new_node(p, N_SUBSHELL);
        advance(p);
        n->a = required_list(p);
        if (peek(p) == ')') advance(p);
        else unexpected(p);
    } else if (word_is(p, "{")) {
        n = new_node(p, N_GROUP);
        advance(p);
        n->a = required_list(p);
        expect_word(p, "}");
    } else if (word_is(p, "if")) {
        n = parse_if(p);
    } else if (word_is(p, "while") || word_is(p, "until")) {
        n = new_node(p, word_is(p, "while") ? N_WHILE : N_UNTIL);
        advance(p);
        n->a = required_list(p);
        n->b = parse_do_group(p);
    } else if (word_is(p, "for")) {
        n = parse_for(p);
    } else if (word_is(p, "case")) {
        n = parse_case(p);
    }
    if (n) {
        struct redir **tail = &n->redirs;
        while (!p->error[0] && parse_redirection(p, &tail)) {}
    }
    return n;
}

static struct node *parse_function(struct parser *p, const char *name, int line)
{
    struct node *n = new_node(p, N_FUNC);
    n->line = line;
    n->name = name;
    advance(p);                                         /* ( */
    if (peek(p) != ')') {
        unexpected(p);
        return n;
    }
    advance(p);
    skip_newlines(p);
    n->a = parse_compound(p);
    if (!n->a) unexpected(p);
    return n;
}

static struct node *parse_simple(struct parser *p)
{
    struct node *n = new_node(p, N_CMD);
    struct word **words = &n->words, **assigns = &n->assigns;
    struct redir **redirs = &n->redirs;
    bool any = false;
    p->alias_next = 0;
    while (!p->error[0]) {
        if (parse_redirection(p, &redirs)) {
            any = true;
            continue;
        }
        if (peek(p) != T_WORD) break;
        bool after_alias = p->alias_next && p->start >= p->alias_next;
        if ((!n->words || after_alias) && try_alias(p)) {
            /* The alias may start a compound command. */
            if (!any && (peek(p) == '(' || word_is(p, "{") || word_is(p, "if") || word_is(p, "for") ||
                         word_is(p, "while") || word_is(p, "until") || word_is(p, "case")))
                return parse_compound(p);
            continue;
        }
        if (after_alias) p->alias_next = 0;
        any = true;
        if (!n->words) {
            size_t name = name_length(p->s + p->start, p->s + p->end);
            if (name && p->s[p->start + name] == '=' && p->start + name < p->end) {
                add_word(p, &assigns);
                continue;
            }
        }
        add_word(p, &words);
        if (n->words && !n->words->next && !n->assigns && !n->redirs && peek(p) == '(') {
            bool quoted;
            const char *name = n->words->text;
            if (!name_length(name, name + strlen(name)) || strpbrk(name, "\"'\\$`")) {
                unexpected(p);
                return n;
            }
            return parse_function(p, unquote((char *)name, &quoted), n->line);
        }
    }
    if (!any && !p->error[0]) unexpected(p);
    return n;
}

static struct node *parse_pipeline(struct parser *p)
{
    bool negate = false;
    peek(p);
    size_t start = p->start;
    if (++p->depth > MAX_DEPTH) {
        set_error(p, "syntax error: nested too deeply");
        p->depth--;
        return new_node(p, N_CMD);
    }
    while (accept_word(p, "!")) negate = !negate;
    struct node *first = NULL, **tail = &first;
    int count = 0;
    for (;;) {
        struct node *n = at_closing_word(p) ? NULL : parse_compound(p);
        if (!n && !p->error[0] && at_closing_word(p)) unexpected(p);
        if (!n) n = parse_simple(p);
        *tail = n;
        tail = &n->next;
        count++;
        if (p->error[0] || peek(p) != '|') break;
        advance(p);
        skip_newlines(p);
    }
    p->depth--;
    struct node *result = first;
    if (count > 1) {
        result = new_node(p, N_PIPE);
        result->a = first;
    }
    if (!p->error[0] && p->prev_end > start) result->text = arena_text(p->arena, p->s + start, p->prev_end - start);
    if (negate) {
        struct node *not = new_node(p, N_NOT);
        not->a = result;
        not->text = result->text;
        result = not;
    }
    return result;
}

static struct node *parse_and_or(struct parser *p)
{
    peek(p);
    size_t start = p->start;
    struct node *left = parse_pipeline(p);
    while (!p->error[0] && (peek(p) == T_AND || p->token == T_OR)) {
        struct node *n = new_node(p, p->token == T_AND ? N_AND : N_OR);
        advance(p);
        skip_newlines(p);
        n->a = left;
        n->b = parse_pipeline(p);
        if (!p->error[0]) n->text = arena_text(p->arena, p->s + start, p->prev_end - start);
        left = n;
    }
    return left;
}

/* One line, or (compound) commands up to a closing word or ')' or ';;'. */
static struct node *parse_list(struct parser *p, bool compound)
{
    struct node *list = NULL, **tail = NULL;
    if (compound) skip_newlines(p);
    while (!p->error[0]) {
        int t = peek(p);
        if (t == T_EOF || t == T_NEWLINE || t == ')' || t == T_DSEMI || (compound && at_closing_word(p))) break;
        struct node *n = parse_and_or(p);
        if (p->error[0]) return NULL;
        if (!list) {
            list = new_node(p, N_LIST);
            list->line = n->line;
            tail = &list->a;
        }
        if (n->next) {                                  /* cannot happen twice in a list */
            struct node *wrap = new_node(p, N_LIST);
            wrap->a = n;
            n = wrap;
        }
        *tail = n;
        tail = &n->next;
        t = peek(p);
        if (t == '&') {
            /* The flag belongs to the list entry, so give it its own node. */
            struct node *item = new_node(p, N_LIST);
            item->background = true;
            item->text = n->text;
            item->a = n;
            item->line = n->line;
            struct node **slot = &list->a;
            while (*slot != n) slot = &(*slot)->next;
            *slot = item;
            tail = &item->next;
        }
        if (t == '&' || t == ';') advance(p);
        else if (t != T_NEWLINE || !compound) break;
        if (compound) skip_newlines(p);
    }
    return p->error[0] ? NULL : list;
}

struct node *parse_command(struct parser *p, struct arena **arena)
{
    struct node *n = NULL;
    p->error[0] = 0;
    p->incomplete = p->peeked = false;
    p->depth = p->here_count = p->alias_count = 0;
    p->arena = *arena = arena_new();
    if (peek(p) == T_EOF && !p->error[0]) {
        p->eof = true;
        return NULL;
    }
    if (p->token != T_NEWLINE) n = parse_list(p, false);
    if (!p->error[0]) {
        if (peek(p) == T_NEWLINE) advance(p);           /* reads here-documents */
        else if (p->token != T_EOF) unexpected(p);
        else if (p->here_count) read_here_documents(p);
    }
    if (p->error[0]) {
        n = NULL;
        p->pos = p->len;                                /* drop the rest */
    }
    return n;
}

const char *parse_substitution(const char *s, const char *end, struct arena *a,
                               struct node **out, char *error, bool *incomplete)
{
    static int depth;
    struct parser p = {.s = s, .len = end - s, .line = 1, .nested = true, .arena = a};
    *out = NULL;
    if (++depth > MAX_DEPTH) set_error(&p, "nested too deeply");
    else *out = parse_list(&p, true);
    depth--;
    if (!p.error[0]) {
        if (peek(&p) == ')') return s + p.end;
        unexpected(&p);
    }
    /* Only a missing end may be cured by reading another line. */
    *incomplete = p.incomplete;
    snprintf(error, 160, "%s", p.error);
    return NULL;
}

void parser_init(struct parser *p, const char *text, size_t len)
{
    *p = (struct parser){.line = 1};
    cbuf_reset(&p->buf);
    if (len) cbuf_add(&p->buf, text, len);
    p->s = p->buf.s;
    p->len = p->buf.n;
}

void parser_free(struct parser *p)
{
    cbuf_free(&p->buf);
}

void parser_trim(struct parser *p)
{
    size_t rest = p->len - p->pos;
    memmove(p->buf.s, p->buf.s + p->pos, rest);
    p->buf.n = rest;
    p->buf.s[rest] = 0;
    p->s = p->buf.s;
    p->len = rest;
    p->pos = 0;
}
