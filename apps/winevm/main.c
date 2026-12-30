#include <stdio.h>
#include <unistd.h>

int main(void)
{
    execl("/Applications/pcapps.miniapp/pcapps", "pcapps", "--linux=wine", (char *)0);
    perror("winevm");
    return 1;
}
