/* Threads: several workers share the parts of a computation. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#define WORKERS 4
#define PARTS 64
#define NUMBERS 200000

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t all_ready = PTHREAD_COND_INITIALIZER;
static pthread_key_t key;                   /* a value of its own for every thread */
static int next_part, ready;
static long long total;

/* How many steps the Collatz sequence of n takes to reach 1. */
static int steps(long long n)
{
    int count = 0;
    for (; n != 1; count++) n = n % 2 ? 3 * n + 1 : n / 2;
    return count;
}

static void *work(void *argument)
{
    long long sum = 0;
    int parts = 0;

    pthread_setspecific(key, argument);
    pthread_mutex_lock(&lock);              /* wait until all workers are here */
    if (++ready == WORKERS) pthread_cond_broadcast(&all_ready);
    while (ready < WORKERS) pthread_cond_wait(&all_ready, &lock);
    pthread_mutex_unlock(&lock);

    for (;;) {
        pthread_mutex_lock(&lock);
        int part = next_part++;
        pthread_mutex_unlock(&lock);
        if (part >= PARTS) break;
        for (int n = part + 1; n <= NUMBERS; n += PARTS) sum += steps(n);
        parts++;
    }
    pthread_mutex_lock(&lock);
    total += sum;
    pthread_mutex_unlock(&lock);
    return pthread_getspecific(key) == argument ? (void *)(size_t)parts : NULL;
}

int main(void)
{
    pthread_t threads[WORKERS];
    int parts = 0;

    pthread_key_create(&key, NULL);
    for (int i = 0; i < WORKERS; i++) {
        int error = pthread_create(&threads[i], NULL, work, &threads[i]);
        if (error) {
            fprintf(stderr, "threads: no new thread, error %d\n", error);
            return 1;
        }
    }
    for (int i = 0; i < WORKERS; i++) {
        void *result;
        pthread_join(threads[i], &result);
        parts += (int)(size_t)result;
    }
    printf("%d workers, %d parts, %lld steps\n", WORKERS, parts, total);
    return 0;
}
