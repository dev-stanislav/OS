#include <stdio.h>
#include <unistd.h>

int main(void)
{
    execl("/Applications/pcapps.miniapp/pcapps", "pcapps", "--linux=steam", (char *)0);
    perror("steamvm");
    return 1;
}
