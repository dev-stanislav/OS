/* Every access that a compiler makes to thread-local variables, in several
 * threads at the same time.  Compiled by tcc and by clang, linked with
 * thread_other.c of either; the output must always be the same. */
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "thread.h"

#define THREADS 4

static _Thread_local int own = 100;
static _Thread_local unsigned char bytes[8];
static _Thread_local long long wide = -3;
static _Thread_local float fraction = 0.5f;
static _Thread_local int (*function)(void) = calls_in_this_thread;
static char results[THREADS + 1][400];
static int size = sizeof(shared_zeros) + sizeof own;     /* no access, a constant */

static int square(int v) { return v * v; }

static void work(int number)
{
    char *out = results[number];
    int *counter = address_of_counter(), local[4] = { 0 };
    extern _Thread_local const char *shared_text;

    /* two variables, comparisons and calls in one expression */
    for (int i = 0; i < 1000 * number; i++) own += i & 1 ? 1 : square(own) == -1;
    shared_counter += number;
    ++*counter;
    counter[0]++;
    out += sprintf(out, "%d: own %d shared %d %d", number, own--, shared_counter, counter == &shared_counter);
    wide = wide * number + (1LL << 33);
    wide++;
    fraction += number;
    out += sprintf(out, " wide %lld fraction %g", wide, fraction * 2);
    for (int i = 0; i < 8; i++) bytes[i] = (unsigned char)(i * number);
    local[bytes[1] & 3] = bytes[7];
    memcpy(bytes + 1, &bytes[4], 3);
    out += sprintf(out, " bytes %d %d %d %d", bytes[1], *(bytes + 3), bytes[bytes[1] ? 7 : 0], local[number & 3]);
    out += sprintf(out, " point %.1f", use_point(number));
    struct point copy = shared_point;
    copy.x -= 1LL << 40;
    out += sprintf(out, " %lld %.1f %s %u %u", copy.x, copy.y, copy.name, copy.flag, copy.rest);
    if (number & 1) shared_text = "changed";
    out += sprintf(out, " text %s %c", shared_text, shared_text[1]);
    shared_wide *= number;
    shared_zeros[999] -= number;
    out += sprintf(out, " %.2Lf %d %d", shared_wide, shared_zeros[999], shared_zeros[0]);
    function(), function();
    shared_point = (struct point){ .x = number };
    out += sprintf(out, " calls %d", calls_in_this_thread() + (shared_point.x == number && !shared_point.name[0]) * 10);
    out += sprintf(out, " %s", own > 100 && wide > 0 && !(number == 9 || fraction < 0) ? "end" : "wrong");
}

static void *start(void *number)
{
    work((int)(intptr_t)number);
    return NULL;
}

int main(void)
{
    pthread_t threads[THREADS + 1];
    for (int i = 1; i <= THREADS; i++) pthread_create(&threads[i], NULL, start, (void *)(intptr_t)i);
    for (int i = 1; i <= THREADS; i++) pthread_join(threads[i], NULL);
    printf("main: own %d shared %d wide %lld calls %d size %d\n", own, shared_counter, wide,
           calls_in_this_thread(), size);
    for (int i = 1; i <= THREADS; i++) puts(results[i]);
    return 0;
}
