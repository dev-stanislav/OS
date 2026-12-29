// Use the compiler's regular C runtime and Windows SDK headers.
#ifdef GUI
#include <windows.h>
int WINAPI WinMain(HINSTANCE app, HINSTANCE previous, LPSTR args, int show)
{
    return MessageBoxW(NULL, L"Hello from WinMain!", L"Windows", MB_OK) == IDOK ? 0 : 1;
}
#else
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void done(void) { puts("atexit"); }

static int compare(const void* left, const void* right)
{
    int a = *(const int*)left, b = *(const int*)right;
    return (a > b) - (a < b);
}

static int generated(void)
{
    int board[] = {4, 11, 8, 2, 4, 1, 7, 3, -2};
    int expected[] = {-2, 1, 2, 3, 4, 4, 7, 8, 11};
    int row, used = -1;
    volatile double y = 2.0, x = -2.0;
    volatile int letter = 'Z';
    qsort(board, sizeof(board) / sizeof(*board), sizeof(*board), compare);
    if (memcmp(board, expected, sizeof(board))) return 10;
    if (sscanf("12:rest", "%d:%n", &row, &used) != 1 || used != 3 || row != 12) return 11;
    if (!(isalpha)(letter) || (isalpha)('5')) return 12;
    if (atan2(y, x) < 2.35 || atan2(y, x) > 2.36 || atan(y) < 1.1 || atan(y) > 1.11) return 13;
    return 0;
}

int main(int argc, char** argv)
{
    if (argc == 2) {
        if (!strcmp(argv[1], "board")) return generated();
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
