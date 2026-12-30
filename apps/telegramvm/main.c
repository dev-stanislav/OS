#include <stdio.h>
#include <unistd.h>

int main(void)
{
    execl("/Applications/pcapps.miniapp/pcapps", "pcapps", "--linux=telegram", (char *)0);
    perror("telegramvm");
    return 1;
}
