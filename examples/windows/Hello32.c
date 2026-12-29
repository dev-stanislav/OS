#include "win.h"

WIN(kernel32, 0, const char*, GetCommandLineA, (void));

CRT(int, scanf, (const char*, ...));
CRT(char*, strstr, (const char*, const char*));

void start(void)
{
    printf("Hello from Windows x86!\n");
    printf("Command line: %s\n", GetCommandLineA());
    if (strstr(GetCommandLineA(), " --sum")) {
        int a, b;
        printf("Enter two whole numbers: ");
        if (scanf("%d %d", &a, &b) != 2) {
            printf("Expected two integers.\n");
            ExitProcess(2);
            return;
        }
        printf("Sum = %lld\n", (long long)a + b);
        ExitProcess(0);
        return;
    }
    volatile int count = 10;
    unsigned sum = 0;
    for (int n = 1; n <= count; ++n) sum += n;
    printf("Sum 1..%d = %u\n", count, sum);
    ExitProcess(sum == 55 ? 0 : 1);
}
