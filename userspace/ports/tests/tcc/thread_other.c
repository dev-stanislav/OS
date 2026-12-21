#include "thread.h"

static int target = 9;
_Thread_local int shared_counter = 5;
__thread struct point shared_point = { 1LL << 40, 2.5, "point", 5, 300 };
_Thread_local const char *shared_text = "initial text";
_Thread_local long double shared_wide = 0.1L;
_Thread_local short shared_zeros[1000];
static _Alignas(64) _Thread_local char aligned[3] = { 1, 2, 3 };
static _Thread_local int *pointer = &target;

int *address_of_counter(void) { return &shared_counter; }

double use_point(int add)
{
    struct point *p = &shared_point;
    shared_point.x += add;
    p->y *= 2;
    shared_point.flag++;
    shared_point.rest -= 1;
    shared_point.name[0] = 'P';
    if ((uintptr_t)aligned % 64 || aligned[2] != 3 || pointer != &target) return -1;
    return (double)p->x + shared_point.y;
}

int calls_in_this_thread(void)
{
    static _Thread_local int calls;
    return ++calls;
}
