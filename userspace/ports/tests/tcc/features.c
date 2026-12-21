/* The half of features.cpp that tcc compiles. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

int common_symbol;
extern int clang_common[3];
int add_common(void);
int check_features(void), call_overridden(void), next_ticket(void), thread_sum(void);
const char *thread_text(void);
void *thread_address(void);

int overridden(void) { return 2; }
int from_c(int v) { return v + 1; }
__attribute__((constructor)) static void c_constructor(void) { common_symbol = 10; }
__attribute__((destructor)) static void c_destructor(void) { printf("destructor in C\n"); }

static void *thread(void *argument)
{
    int first = next_ticket();
    next_ticket();
    printf("thread %d %d %s %d %s\n", first, thread_sum(), thread_text(), (int)((uintptr_t)thread_address() % 32),
           (const char *)argument);
    return NULL;
}

int main(void)
{
    pthread_t id;
    printf("features %d, overridden %d\n", check_features(), call_overridden());
    add_common();
    printf("common %d %d\n", add_common() + clang_common[2], (int)((uintptr_t)clang_common % 64));
    next_ticket();
    if (pthread_create(&id, NULL, thread, "argument") || pthread_join(id, NULL)) printf("no threads\n");
    printf("main %d %d %s %d\n", next_ticket(), thread_sum(), thread_text(), (int)((uintptr_t)thread_address() % 32));
    return 0;
}
