/* nc - connect the terminal or a pipe with a TCP or UDP port. */
#include <arpa/inet.h>
#include <cmd.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static const char help[] =
    "Usage: nc [-u] [-v] [-w SECONDS] [-N] HOST PORT\n"
    "       nc -z [-v] [-w SECONDS] HOST PORT[-LAST]\n"
    "       nc -l [-k] [-u] [-v] [ADDRESS] PORT\n"
    "Copy the input to a network connection and what arrives to the output.\n\n"
    "  -l  wait for a connection       -k  and for the next one afterwards\n"
    "  -u  UDP instead of TCP          -z  only test whether ports are open\n"
    "  -w SECONDS  give up after this time without data\n"
    "  -N  end when the input ends     -v  say what happens\n";

static bool udp, verbose, stop_at_end;
static int patience = -1;

static void say(const char *what, const struct sockaddr_in *a)
{
    if (verbose) fprintf(stderr, "nc: %s %s port %d\n", what, inet_ntoa(a->sin_addr), ntohs(a->sin_port));
}

static uint16_t parse_port(const char *s)
{
    long long n;
    if (cmd_number(s, 1, 65535, &n)) return (uint16_t)n;
    struct servent *service = getservbyname(s, udp ? "udp" : "tcp");
    if (!service) cmd_usage("'%s' is not a port", s);
    return ntohs((uint16_t)service->s_port);
}

static struct in_addr resolve(const char *host)
{
    struct addrinfo want = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *found;
    int problem = getaddrinfo(host, NULL, &want, &found);
    if (problem) cmd_diex(1, "%s: %s", host, gai_strerror(problem));
    struct in_addr a = ((struct sockaddr_in *)found->ai_addr)->sin_addr;
    freeaddrinfo(found);
    return a;
}

/* connect() that gives up after `patience`. */
static int connect_to(const struct sockaddr_in *a)
{
    int fd = socket(AF_INET, (udp ? SOCK_DGRAM : SOCK_STREAM) | SOCK_CLOEXEC, 0), error = 0;
    socklen_t size = sizeof(error);
    if (fd < 0) cmd_die(1, "cannot open a socket");
    int flags = fcntl(fd, F_GETFL);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    if (connect(fd, (const struct sockaddr *)a, sizeof(*a))) {
        struct pollfd p = {.fd = fd, .events = POLLOUT};
        if (errno != EINPROGRESS) error = errno;
        else if (poll(&p, 1, patience) <= 0) error = ETIMEDOUT;
        else getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size);
    }
    fcntl(fd, F_SETFL, flags);
    if (!error) return fd;
    close(fd);
    errno = error;
    return -1;
}

static void transfer(int fd)
{
    static char buf[16384];
    bool input = true;
    for (;;) {
        struct pollfd p[2] = {{.fd = fd, .events = POLLIN}, {.fd = input ? 0 : -1, .events = POLLIN}};
        int n = poll(p, 2, patience);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;                     /* silence for too long */
        if (p[0].revents) {
            ssize_t got = recv(fd, buf, sizeof(buf), 0);
            if (got < 0 && errno != EINTR) {
                cmd_err("connection");
                return;
            }
            if (got == 0 && !udp) return;
            if (got > 0 && !cmd_write_all(1, buf, got)) cmd_die(1, "output");
        }
        if (input && p[1].revents) {
            ssize_t got = read(0, buf, sizeof(buf));
            if (got > 0) {
                for (ssize_t done = 0, sent; done < got; done += sent) {
                    sent = send(fd, buf + done, got - done, MSG_NOSIGNAL);
                    if (sent < 0 && errno == EINTR) sent = 0;
                    if (sent < 0) {
                        cmd_err("connection");
                        return;
                    }
                }
            } else if (got == 0 || errno != EINTR) {
                input = false;
                if (stop_at_end && udp) return;
                if (!udp) shutdown(fd, SHUT_WR);
            }
        }
    }
}

static void listen_on(const struct sockaddr_in *a, bool again)
{
    int one = 1, fd = socket(AF_INET, (udp ? SOCK_DGRAM : SOCK_STREAM) | SOCK_CLOEXEC, 0);
    if (fd < 0) cmd_die(1, "cannot open a socket");
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(fd, (const struct sockaddr *)a, sizeof(*a)) || (!udp && listen(fd, 5))) cmd_die(1, "port %d", ntohs(a->sin_port));
    say("waiting at", a);
    do {
        struct sockaddr_in from = {0};
        socklen_t size = sizeof(from);
        if (udp) {
            /* The first packet decides who is on the other side. */
            char c;
            if (recvfrom(fd, &c, 1, MSG_PEEK, (struct sockaddr *)&from, &size) < 0 ||
                connect(fd, (struct sockaddr *)&from, sizeof(from))) cmd_die(1, "connection");
            say("packet from", &from);
            transfer(fd);
            break;
        }
        int client = accept4(fd, (struct sockaddr *)&from, &size, SOCK_CLOEXEC);
        if (client < 0) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            cmd_die(1, "accept");
        }
        say("connection from", &from);
        transfer(client);
        close(client);
    } while (again);
    close(fd);
}

int main(int argc, char **argv)
{
    int c;
    bool server = false, again = false, scan = false;
    double seconds;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "lkuzvw:Nn", "listen:l")) != -1) {
        switch (c) {
        case 'l': server = true; break;
        case 'k': again = true; break;
        case 'u': udp = true; break;
        case 'z': scan = true; break;
        case 'v': verbose = true; break;
        case 'N': stop_at_end = true; break;
        case 'w':
            if (!cmd_duration(cmd_optarg, &seconds) || seconds > 1e6) cmd_usage("-w needs a time");
            patience = (int)(seconds * 1000);
            break;
        }
    }
    int n = argc - cmd_optind;
    if (n > 2 || n < (server ? 1 : 2)) cmd_usage(server ? "a port is needed" : "host and port are needed");
    struct sockaddr_in a = {.sin_family = AF_INET};
    if (n == 2) a.sin_addr = resolve(argv[cmd_optind]);
    char *port = argv[argc - 1], *dash = scan ? strchr(port, '-') : NULL;
    if (dash) *dash++ = 0;
    int first = parse_port(port), last = dash ? parse_port(dash) : first;
    if (scan) {
        if (udp) cmd_usage("-z only works with TCP");
        bool any = false;
        for (int k = first; k <= last; k++) {
            a.sin_port = htons((uint16_t)k);
            int fd = connect_to(&a);
            if (fd < 0) {
                if (verbose) cmd_err("port %d", k);
                continue;
            }
            close(fd);
            any = true;
            printf("port %d is open\n", k);
        }
        cmd_finish();
        return !any;
    }
    a.sin_port = htons((uint16_t)first);
    if (server) {
        listen_on(&a, again);
        return cmd_finish();
    }
    int fd = connect_to(&a);
    if (fd < 0) cmd_die(1, "%s port %d", argv[cmd_optind], first);
    say("connected to", &a);
    transfer(fd);
    close(fd);
    return cmd_finish();
}
