#include "authd.h"

#include <base/files.h>

#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

int main()
{
    if (geteuid() != 0) return base::logError("must run as root"), 1;
    signal(SIGPIPE, SIG_IGN);
    umask(022);
    if (chdir("/") < 0) base::logError("/: %s", std::strerror(errno));
    static authd::Authority authority(authd::systemPlatform());
    if (authd::serve(authority, base::rootPath(AUTHD_SOCKET), -1)) return 0;
    base::logError("%s: %s", AUTHD_SOCKET, std::strerror(errno));
    return 1;
}
