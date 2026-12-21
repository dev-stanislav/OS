// Things that object files of clang contain, linked by tcc: constructors with
// and without priority, thread-local variables, weak symbols, sections with
// bounds, common symbols, COMDAT groups, relocations through .got.
#include <stddef.h>

void operator delete(void *) noexcept {}
void operator delete(void *, size_t) noexcept {}

extern "C" {
int printf(const char *format, ...);
int from_c(int v);
extern int common_symbol;
__attribute__((weak)) int not_defined(int v);
__attribute__((weak)) extern int not_defined_data;
__attribute__((weak)) int overridden(void) { return 1; }
int call_overridden(void);
int next_ticket(void);
int thread_sum(void);
const char *thread_text(void);
void *thread_address(void);
extern __thread int c_thread_number;
extern int __start_plugins[], __stop_plugins[];
extern char __bss_start[], _end[], etext[], edata[];
int check_features(void);
}

#define PLUGIN(name, value) static int name __attribute__((section("plugins"), used)) = value;
PLUGIN(first_plugin, 100)
PLUGIN(second_plugin, 200)

static char order[16];
static int length;
struct Trace {
    char c;
    explicit Trace(char v) : c(v) { order[length++] = v; }
    ~Trace() { printf("destructor %c\n", c); }
};
static Trace trace('3');
__attribute__((constructor(101))) static void early() { order[length++] = '1'; }
__attribute__((constructor(65000))) static void late() { order[length++] = '2'; }
__attribute__((destructor)) static void at_end() { printf("destructor function\n"); }

thread_local int number = 42;
thread_local char text[24] = "thread text";
alignas(32) static thread_local long long zeroes[4];

int next_ticket(void) { return number++; }
int thread_sum(void) { zeroes[1] += 5; return number + (int)zeroes[1] + c_thread_number; }
const char *thread_text(void) { return text; }
void *thread_address(void) { return zeroes; }

template <class T> struct Box {
    T value;
    virtual ~Box() {}
    virtual T get() const { return value; }
    static int count;
};
template <class T> int Box<T>::count = 7;
struct Doubled : Box<int> { int get() const override { return value * 2; } };
inline int inline_function(int v) { static int calls; return v + ++calls; }

int call_overridden(void) { return overridden(); }
int check_features(void)
{
    Doubled doubled;
    doubled.value = 21;
    const Box<int> *box = &doubled;
    int sum = 0;
    for (int *p = __start_plugins; p < __stop_plugins; p++) sum += *p;
    common_symbol += 3;
    int *volatile data = &not_defined_data;
    printf("order %s, box %d %d, inline %d %d, plugins %d, weak %d %d\n", order, box->get(), Box<int>::count,
           inline_function(1), inline_function(1), sum, not_defined ? not_defined(1) : -1, data == nullptr);
    printf("bounds %d %d\n", +etext > (char *)&check_features, +edata <= +_end && +__bss_start <= +_end);
    return from_c(sum) + common_symbol;
}
