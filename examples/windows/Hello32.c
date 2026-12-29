#include "win.h"

WIN(kernel32, 0, const char*, GetCommandLineA, (void));

void start(void)
{
    printf("Hello from Windows x86!\n");
    printf("Command line: %s\n", GetCommandLineA());
    volatile int count = 10;
    unsigned sum = 0;
    for (int n = 1; n <= count; ++n) sum += n;
    printf("Sum 1..%d = %u\n", count, sum);
    ExitProcess(sum == 55 ? 0 : 1);
}
