/* Checks and formats JSON (RFC 8259): json [-c] [-i spaces] [file]
 *
 *   -c  compact: no spaces and line breaks
 *   -i  spaces for each level, 2 without this option
 *
 * Mistakes are reported with their line and column, the exit status is 1. */
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef enum { JSON_NULL, JSON_FALSE, JSON_TRUE, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } Type;

typedef struct Value {
    Type type;
    char *key;                      /* in an object */
    char *text;                     /* JSON_NUMBER as written, JSON_STRING in UTF-8 */
    struct Value *first, *last;     /* members of JSON_ARRAY and JSON_OBJECT */
    struct Value *next;
} Value;

typedef struct {
    const char *name, *at, *line;
    int line_number, depth;
    jmp_buf stop;
} Parser;

#define MAX_DEPTH 200

/* --- Reading ------------------------------------------------------------- */
static _Noreturn void fail(Parser *parser, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "%s:%d:%d: ", parser->name, parser->line_number, (int)(parser->at - parser->line) + 1);
    vfprintf(stderr, format, arguments);
    fprintf(stderr, "\n");
    va_end(arguments);
    longjmp(parser->stop, 1);
}

static void *allocate(size_t size)
{
    void *memory = calloc(1, size);
    if (!memory) {
        fprintf(stderr, "json: out of memory\n");
        exit(2);
    }
    return memory;
}

static void skip_space(Parser *parser)
{
    for (;; parser->at++) {
        if (*parser->at == '\n') parser->line_number++, parser->line = parser->at + 1;
        else if (*parser->at != ' ' && *parser->at != '\t' && *parser->at != '\r') return;
    }
}

static unsigned hexadecimal(Parser *parser)
{
    unsigned value = 0;
    for (int i = 0; i < 4; i++) {
        int c = (unsigned char)parser->at[1];
        if (!isxdigit(c)) fail(parser, "\\u needs four hexadecimal digits");
        value = value * 16 + (isdigit(c) ? c - '0' : tolower(c) - 'a' + 10);
        parser->at++;
    }
    return value;
}

static char *put_utf8(char *to, unsigned c)
{
    if (c < 0x80) {
        *to++ = (char)c;
    } else if (c < 0x800) {
        *to++ = (char)(0xc0 | c >> 6);
        *to++ = (char)(0x80 | (c & 63));
    } else if (c < 0x10000) {
        *to++ = (char)(0xe0 | c >> 12);
        *to++ = (char)(0x80 | (c >> 6 & 63));
        *to++ = (char)(0x80 | (c & 63));
    } else {
        *to++ = (char)(0xf0 | c >> 18);
        *to++ = (char)(0x80 | (c >> 12 & 63));
        *to++ = (char)(0x80 | (c >> 6 & 63));
        *to++ = (char)(0x80 | (c & 63));
    }
    return to;
}

static char *parse_string(Parser *parser)
{
    static const char names[] = "\"\\/bfnrt", values[] = "\"\\/\b\f\n\r\t";
    const char *end = parser->at + 1;
    char *result, *to;

    while (*end && *end != '"') end += *end == '\\' && end[1] ? 2 : 1;
    result = to = allocate((size_t)(end - parser->at) + 1);
    for (parser->at++; *parser->at != '"'; parser->at++) {
        unsigned char c = (unsigned char)*parser->at;
        if (!c || c == '\n') fail(parser, "the string has no end");
        if (c < 0x20) fail(parser, "control character %d in a string", c);
        if (c != '\\') {
            *to++ = (char)c;
            continue;
        }
        c = (unsigned char)*++parser->at;
        if (c == 'u') {
            unsigned code = hexadecimal(parser);
            if (code >= 0xd800 && code < 0xdc00 && parser->at[1] == '\\' && parser->at[2] == 'u') {
                parser->at += 2;
                code = 0x10000 + ((code - 0xd800) << 10) + (hexadecimal(parser) - 0xdc00);
            }
            if (!code || (code >= 0xd800 && code < 0xe000) || code > 0x10ffff) fail(parser, "bad character code");
            to = put_utf8(to, code);
        } else {
            const char *name = c ? strchr(names, c) : NULL;
            if (!name) fail(parser, "unknown escape sequence");
            *to++ = values[name - names];
        }
    }
    parser->at++;
    return result;
}

static char *parse_number(Parser *parser)
{
    const char *start = parser->at, *p = start;
    if (*p == '-') p++;
    if (*p == '0') p++;
    else while (isdigit((unsigned char)*p)) p++;
    if (p == start || !isdigit((unsigned char)p[-1])) fail(parser, "a value is missing here");
    if (*p == '.') {
        p++;
        if (!isdigit((unsigned char)*p)) fail(parser, "digits are missing after the point");
        while (isdigit((unsigned char)*p)) p++;
    }
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-') p++;
        if (!isdigit((unsigned char)*p)) fail(parser, "digits are missing in the exponent");
        while (isdigit((unsigned char)*p)) p++;
    }
    if (isalnum((unsigned char)*p)) fail(parser, "bad number");
    if (!isfinite(strtod(start, NULL))) fail(parser, "the number is too large");
    char *text = allocate((size_t)(p - start) + 1);
    memcpy(text, start, (size_t)(p - start));
    parser->at = p;
    return text;
}

static Value *parse_value(Parser *parser);

static void parse_members(Parser *parser, Value *value)
{
    const char end = value->type == JSON_OBJECT ? '}' : ']';
    if (++parser->depth > MAX_DEPTH) fail(parser, "more than %d levels", MAX_DEPTH);
    parser->at++;
    skip_space(parser);
    while (*parser->at != end) {
        char *key = NULL;
        if (value->first) {
            if (*parser->at != ',') fail(parser, "expected ',' or '%c'", end);
            parser->at++;
            skip_space(parser);
        }
        if (value->type == JSON_OBJECT) {
            if (*parser->at != '"') fail(parser, "expected a name in quotes");
            key = parse_string(parser);
            skip_space(parser);
            if (*parser->at != ':') fail(parser, "expected ':' after \"%s\"", key);
            parser->at++;
        }
        Value *member = parse_value(parser);
        member->key = key;
        if (value->last) value->last->next = member;
        else value->first = member;
        value->last = member;
        skip_space(parser);
    }
    parser->at++;
    parser->depth--;
}

static Value *parse_value(Parser *parser)
{
    static const char *const words[] = { "null", "false", "true" };
    Value *value = allocate(sizeof(*value));

    skip_space(parser);
    for (int i = 0; i < 3; i++) {
        size_t length = strlen(words[i]);
        if (!strncmp(parser->at, words[i], length) && !isalnum((unsigned char)parser->at[length])) {
            value->type = (Type)i;
            parser->at += length;
            return value;
        }
    }
    switch (*parser->at) {
    case '{': value->type = JSON_OBJECT, parse_members(parser, value); break;
    case '[': value->type = JSON_ARRAY, parse_members(parser, value); break;
    case '"': value->type = JSON_STRING, value->text = parse_string(parser); break;
    case 0: fail(parser, "a value is missing at the end");
    default: value->type = JSON_NUMBER, value->text = parse_number(parser);
    }
    return value;
}

/* --- Writing ------------------------------------------------------------- */
static bool compact;
static int indent = 2;

static void print_string(const char *text)
{
    putchar('"');
    for (; *text; text++) {
        unsigned char c = (unsigned char)*text;
        if (c == '"' || c == '\\') printf("\\%c", c);
        else if (c == '\n') printf("\\n");
        else if (c == '\t') printf("\\t");
        else if (c < 0x20) printf("\\u%04x", c);
        else putchar(c);
    }
    putchar('"');
}

static void new_line(int level)
{
    if (!compact) printf("\n%*s", level * indent, "");
}

static void print_value(const Value *value, int level)
{
    static const char *const words[] = { "null", "false", "true" };
    if (value->type <= JSON_TRUE) {
        printf("%s", words[value->type]);
    } else if (value->type == JSON_NUMBER) {
        printf("%s", value->text);
    } else if (value->type == JSON_STRING) {
        print_string(value->text);
    } else {
        putchar(value->type == JSON_OBJECT ? '{' : '[');
        for (const Value *member = value->first; member; member = member->next) {
            new_line(level + 1);
            if (member->key) {
                print_string(member->key);
                printf(compact ? ":" : ": ");
            }
            print_value(member, level + 1);
            if (member->next) putchar(',');
        }
        if (value->first) new_line(level);
        putchar(value->type == JSON_OBJECT ? '}' : ']');
    }
}

static void free_value(Value *value)
{
    while (value) {
        Value *next = value->next;
        free_value(value->first);
        free(value->key);
        free(value->text);
        free(value);
        value = next;
    }
}

/* --- The program ------------------------------------------------------------ */
static char *read_all(FILE *file)
{
    size_t length = 0, size = 4096, n;
    char *text = allocate(size);
    while ((n = fread(text + length, 1, size - length - 1, file)) > 0) {
        length += n;
        if (length + 1 == size) {
            char *bigger = realloc(text, size *= 2);
            if (!bigger) exit(2);
            text = bigger;
        }
    }
    text[length] = 0;
    return text;
}

int main(int argc, char **argv)
{
    Parser parser = { .name = "input", .line_number = 1 };
    FILE *file = stdin;
    int option;

    while ((option = getopt(argc, argv, "ci:")) != -1) {
        if (option == 'c') {
            compact = true;
        } else if (option == 'i') {
            indent = atoi(optarg);
        } else {
            fprintf(stderr, "usage: json [-c] [-i spaces] [file]\n");
            return 2;
        }
    }
    if (optind < argc) {
        parser.name = argv[optind];
        file = fopen(parser.name, "r");
        if (!file) {
            fprintf(stderr, "json: %s: %s\n", parser.name, strerror(errno));
            return 2;
        }
    }
    char *text = read_all(file);
    parser.at = parser.line = text;
    if (setjmp(parser.stop)) return 1;
    Value *value = parse_value(&parser);
    skip_space(&parser);
    if (*parser.at) fail(&parser, "unexpected text after the value");
    print_value(value, 0);
    putchar('\n');
    free_value(value);
    free(text);
    return 0;
}
