/* nslookup - ask for the address of a name. */
#include <arpa/inet.h>
#include <cmd.h>
#include <netdb.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>

static const char help[] =
    "Usage: nslookup NAME|ADDRESS...\n"
    "Print the IPv4 addresses of a name, or the name of an address.\n";

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    if (argc < 2) cmd_usage("missing name");
    for (int i = 1; i < argc; i++) {
        struct in_addr a;
        if (inet_aton(argv[i], &a)) {
            struct sockaddr_in from = {.sin_family = AF_INET, .sin_addr = a};
            char name[256];
            int problem = getnameinfo((struct sockaddr *)&from, sizeof(from), name, sizeof(name), NULL, 0, NI_NAMEREQD);
            if (problem) cmd_errx("%s: %s", argv[i], gai_strerror(problem));
            else printf("%s  %s\n", argv[i], name);
            continue;
        }
        struct addrinfo want = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_flags = AI_CANONNAME}, *found;
        int problem = getaddrinfo(argv[i], NULL, &want, &found);
        if (problem) {
            cmd_errx("%s: %s", argv[i], gai_strerror(problem));
            continue;
        }
        if (found->ai_canonname && strcasecmp(found->ai_canonname, argv[i])) printf("%s is %s\n", argv[i], found->ai_canonname);
        for (struct addrinfo *f = found; f; f = f->ai_next)
            printf("%s  %s\n", argv[i], inet_ntoa(((struct sockaddr_in *)f->ai_addr)->sin_addr));
        freeaddrinfo(found);
    }
    return cmd_finish();
}
