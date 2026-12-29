#include "win.h"

void start(void)
{
    int choice = MessageBoxW(0, L"Вітаю з Windows EXE!\nПоказати ще одне повідомлення?", L"MiniOS  •  x86", 0x24);
    if (choice == 6) MessageBoxW(0, L"Працює і український текст.", L"Unicode", 0x40);
    ExitProcess(0);
}
