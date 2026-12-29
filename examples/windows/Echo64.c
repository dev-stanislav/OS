#include "win.h"

static void print(const char* s, unsigned n)
{
    Dword written;
    if (!WriteFile(GetStdHandle(-11), s, n, &written, 0) || written != n) ExitProcess(1);
}

void start(void)
{
    static const char question[] = "Windows x64 console\nWhat is your name? ";
    print(question, sizeof(question) - 1);
    char line[128];
    Dword n;
    if (!ReadFile(GetStdHandle(-10), line, sizeof(line), &n, 0)) ExitProcess(2);
    while (n && (line[n-1] == '\r' || line[n-1] == '\n')) --n;
    if (n) {
        print("Hello, ", 7);
        print(line, n);
        print("!\n", 2);
    }
    ExitProcess(0);
}
