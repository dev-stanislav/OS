#include "test.h"
#include <locale.h>
#include <time.h>

static struct test *tests, **end = &tests;
int checks, failures, scale = 1;

void add_test(struct test *t)
{
    *end = t;
    end = &t->next;
}

int main(int argc, char **argv)
{
    const char *only = NULL;
    int verbose = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) verbose = 1;
        else if (!strcmp(argv[i], "-x") && i + 1 < argc) scale = atoi(argv[++i]);
        else only = argv[i];
    }
    int count = 0;
    setlocale(LC_CTYPE, "C.UTF-8");
    for (struct test *t = tests; t; t = t->next) {
        if (only && strncmp(t->name, only, strlen(only))) continue;
        int before = failures;
        clock_t start = clock();
        if (verbose) printf("  %-20s", t->name), fflush(stdout);
        t->run();
        double secs = (double)(clock() - start) / CLOCKS_PER_SEC;
        if (verbose) printf(" %s %.2f s\n", failures == before ? "ok" : "FAILED", secs);
        else if (failures != before) printf("FAILED %s\n", t->name);
        count++;
    }
    printf("libc: %d tests, %d checks, %d failures\n", count, checks, failures);
    return failures != 0;
}
