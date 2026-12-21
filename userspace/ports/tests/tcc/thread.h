/* Thread-local variables that thread_main.c and thread_other.c share. */
#include <stdint.h>

struct point { long long x; double y; char name[6]; unsigned flag : 3, rest : 9; };

extern _Thread_local int shared_counter;
extern __thread struct point shared_point;
extern _Thread_local const char *shared_text;
extern _Thread_local long double shared_wide;
extern _Thread_local short shared_zeros[1000];

int *address_of_counter(void);
double use_point(int add);
int calls_in_this_thread(void);
