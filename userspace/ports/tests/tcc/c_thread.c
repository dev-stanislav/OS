/* C objects of clang: a thread-local variable and, with -fcommon, a common
 * symbol. */
__thread int c_thread_number = 1000;
_Alignas(64) int clang_common[3];
int add_common(void);
int add_common(void) { return ++clang_common[2]; }
