/* The C++ library: cxx/trace.cpp prints the same with this library and with
 * libstdc++. */
#include <stdio.h>
#include <string.h>
#include "test.h"

TEST(cxx_trace)
{
    char a[200], b[200], *x, *y;
    FILE *ours = popen("ASAN_OPTIONS=allocator_may_return_null=1:detect_leaks=1 " CXX_OURS, "r"), *reference = popen(CXX_REFERENCE, "r");
    int lines = 0;
    CHECK(ours && reference, "cannot start the programs");
    if (!ours || !reference) return;
    do {
        x = fgets(a, sizeof(a), ours), y = fgets(b, sizeof(b), reference);
        CHECK(!x == !y && (!x || !strcmp(a, b)), "line %d: %s instead of %s", lines, x ? a : "(end)", y ? b : "(end)");
        lines++;
    } while (x && y && !strcmp(a, b));
    CHECK(lines > 50, "only %d lines", lines);
    CHECK(pclose(ours) == 0, "exit status");
    CHECK(pclose(reference) == 0, "exit status of the reference");
}
