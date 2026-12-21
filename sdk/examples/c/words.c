/* Counts the words of files or of the standard input and prints the most
 * frequent ones: words [-n count] [file...] */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct Word {
    struct Word *next;
    int count;
    char text[];
} Word;

static Word **table;                        /* a hash table with chains */
static size_t slots, used;

static void *allocate(void *old, size_t size)
{
    void *result = realloc(old, size);
    if (!result) {
        perror("words");
        exit(1);
    }
    return result;
}

static size_t hash(const char *text)
{
    unsigned h = 2166136261u;
    while (*text) h = (h ^ (unsigned char)*text++) * 16777619u;
    return h;
}

static void grow(void)
{
    size_t size = slots ? slots * 2 : 64;
    Word **bigger = allocate(NULL, size * sizeof(*bigger));
    memset(bigger, 0, size * sizeof(*bigger));
    for (size_t i = 0; i < slots; i++) {
        for (Word *word = table[i], *next; word; word = next) {
            Word **slot = &bigger[hash(word->text) % size];
            next = word->next;
            word->next = *slot;
            *slot = word;
        }
    }
    free(table);
    table = bigger;
    slots = size;
}

static void count_word(const char *text)
{
    if (used >= slots) grow();
    Word **slot = &table[hash(text) % slots];
    for (Word *word = *slot; word; word = word->next) {
        if (!strcmp(word->text, text)) {
            word->count++;
            return;
        }
    }
    Word *word = allocate(NULL, sizeof(*word) + strlen(text) + 1);
    strcpy(word->text, text);
    word->count = 1;
    word->next = *slot;
    *slot = word;
    used++;
}

static void read_words(FILE *file)
{
    char *text = NULL;
    size_t length = 0, size = 0;
    int c;
    do {
        c = getc(file);
        if (length + 1 >= size) text = allocate(text, size = size * 2 + 16);
        if (c != EOF && (isalnum(c) || c == '\'' || c >= 0x80)) {
            text[length++] = (char)tolower(c);
        } else if (length) {
            text[length] = 0;
            count_word(text);
            length = 0;
        }
    } while (c != EOF);
    free(text);
}

static int by_count(const void *a, const void *b)
{
    const Word *x = *(Word *const *)a, *y = *(Word *const *)b;
    return x->count != y->count ? y->count - x->count : strcmp(x->text, y->text);
}

int main(int argc, char **argv)
{
    int option, limit = 10, status = 0, total = 0;
    size_t n = 0;

    while ((option = getopt(argc, argv, "n:")) != -1) {
        if (option != 'n') {
            fprintf(stderr, "usage: words [-n count] [file...]\n");
            return 2;
        }
        limit = atoi(optarg);
    }
    if (optind == argc) read_words(stdin);
    for (int i = optind; i < argc; i++) {
        FILE *file = fopen(argv[i], "r");
        if (!file) {
            perror(argv[i]);
            status = 1;
            continue;
        }
        read_words(file);
        fclose(file);
    }

    Word **sorted = allocate(NULL, (used + 1) * sizeof(*sorted));
    for (size_t i = 0; i < slots; i++)
        for (Word *word = table[i]; word; word = word->next) sorted[n++] = word, total += word->count;
    qsort(sorted, n, sizeof(*sorted), by_count);
    for (size_t i = 0; i < n && i < (size_t)limit; i++) printf("%6d %s\n", sorted[i]->count, sorted[i]->text);
    printf("%d words, %d different\n", total, (int)n);
    for (size_t i = 0; i < n; i++) free(sorted[i]);
    free(sorted);
    free(table);
    return status;
}
