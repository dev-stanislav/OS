// Compile in the normal MinGW configuration, including its C startup files.
#ifdef GUI
#include <windows.h>
int WINAPI WinMain(HINSTANCE app, HINSTANCE previous, LPSTR args, int show)
{
    return MessageBoxW(NULL, L"Hello from MinGW!", L"Windows x64", MB_OK) == IDOK ? 0 : 1;
}
#else
#include <stdio.h>
#include <stdlib.h>

static void done(void) { puts("atexit"); }

int main(int argc, char** argv)
{
    if (argc == 2) {
        int n, m, count;
        char word[16], buffer[64];
        count = scanf("%d %d %15s", &n, &m, word);
        if (count != 3) return 3;
        int result = n * m;
        snprintf(buffer, sizeof(buffer), "%s=%d", word, result);
        puts(buffer);
        return result == 42 ? 0 : 4;
    }
    if (atexit(done)) return 2;
    int sum = 0;
    for (int i = 1; i < argc; ++i) sum += atoi(argv[i]);
    printf("Sum of %d values: %d\n", argc - 1, sum);
    return sum == 42 ? 0 : 9;
}
#endif
