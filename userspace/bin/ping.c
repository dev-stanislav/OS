/* ping - ask another computer for an answer (ICMP echo). */
#include <arpa/inet.h>
#include <cmd.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: ping [-c COUNT] [-i SECONDS] [-W SECONDS] [-s SIZE] [-q] HOST\n"
    "Send packets to another computer and measure the time until the answer.\n\n"
    "  -c COUNT    stop after COUNT packets   -i SECONDS  pause (1)\n"
    "  -W SECONDS  longest wait for the last answer (3)\n"
    "  -s SIZE     bytes in each packet (56)  -q  only the summary\n\n"
    "Exit status: 0 if there was an answer, 1 if not, 2 after an error.\n";

struct echo {
    uint8_t type, code;
    uint16_t checksum, id, sequence;
};

static volatile sig_atomic_t stop;

static void on_signal(int sig)
{
    (void)sig;
    stop = 1;
}

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static uint16_t checksum(const uint8_t *p, size_t n)
{
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < n; i += 2) sum += (uint32_t)p[i] << 8 | p[i + 1];
    if (n & 1) sum += (uint32_t)p[n - 1] << 8;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return htons((uint16_t)~sum);
}

int main(int argc, char **argv)
{
    int c;
    long long count = -1, size = 56;
    double interval = 1, limit = 3;
    bool quiet = false;
    static uint8_t packet[65536];
    cmd_usage_status = 2;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "c:i:W:s:q4n", "count:c interval:i timeout:W size:s quiet:q")) != -1) {
        if (c == 'c' && !cmd_number(cmd_optarg, 1, 1 << 30, &count)) cmd_usage("-c needs a number");
        if (c == 'i' && (!cmd_duration(cmd_optarg, &interval) || interval < 0.1)) cmd_usage("-i needs a time of 0.1 s or more");
        if (c == 'W' && (!cmd_duration(cmd_optarg, &limit) || limit > 3600)) cmd_usage("-W needs a time");
        if (c == 's' && !cmd_number(cmd_optarg, 8, 65000, &size)) cmd_usage("-s needs a size from 8 to 65000");
        if (c == 'q') quiet = true;
    }
    if (argc - cmd_optind != 1) cmd_usage("one host is needed");
    const char *host = argv[cmd_optind];
    struct addrinfo want = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *found;
    int problem = getaddrinfo(host, NULL, &want, &found);
    if (problem) cmd_diex(2, "%s: %s", host, gai_strerror(problem));
    struct sockaddr_in to = *(struct sockaddr_in *)found->ai_addr;
    freeaddrinfo(found);
    char address[32];
    snprintf(address, sizeof(address), "%s", inet_ntoa(to.sin_addr));
    /* This kind of socket works without root: the kernel sets the id. */
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_ICMP);
    if (fd < 0) cmd_die(2, "cannot open a socket");
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    printf("PING %s (%s): %lld bytes\n", host, address, size);
    fflush(stdout);
    long long sent = 0, received = 0;
    double least = 1e12, most = 0, sum = 0, next = now_ms(), end = 0;
    static uint8_t seen[8192];                  /* one bit for each sequence number */
    while (!stop) {
        double now = now_ms();
        if ((count < 0 || sent < count) && now >= next) {
            struct echo e = {.type = 8, .sequence = htons((uint16_t)sent)};
            memset(packet, 0, sizeof(e) + 8);
            for (long long i = 8; i < size; i++) packet[sizeof(e) + i] = (uint8_t)i;
            memcpy(packet + sizeof(e), &now, sizeof(now));
            memcpy(packet, &e, sizeof(e));
            e.checksum = checksum(packet, sizeof(e) + size);
            memcpy(packet, &e, sizeof(e));
            seen[(uint16_t)sent / 8] &= (uint8_t)~(1 << sent % 8);
            if (sendto(fd, packet, sizeof(e) + size, 0, (struct sockaddr *)&to, sizeof(to)) < 0) cmd_err("%s", address);
            sent++;
            next += interval * 1000;
            if (next < now) next = now;
            end = now + limit * 1000;
        }
        bool last = count >= 0 && sent >= count;
        double wait = (last ? end : next) - now_ms();
        if (last && (wait <= 0 || received >= count)) break;
        struct pollfd p = {.fd = fd, .events = POLLIN};
        if (poll(&p, 1, wait < 0 ? 0 : (int)wait + 1) <= 0) continue;
        struct sockaddr_in from;
        socklen_t len = sizeof(from);
        ssize_t n = recvfrom(fd, packet, sizeof(packet), MSG_DONTWAIT, (struct sockaddr *)&from, &len);
        if (n < 0) {
            if (errno != EAGAIN && errno != EINTR) cmd_err("%s", address);
            continue;
        }
        struct echo e;
        double start;
        if (n < (ssize_t)(sizeof(e) + sizeof(start))) continue;
        memcpy(&e, packet, sizeof(e));
        memcpy(&start, packet + sizeof(e), sizeof(start));
        double took = now_ms() - start;
        if (e.type != 0 || !(took >= 0 && took < 1e7)) continue;
        uint16_t number = ntohs(e.sequence);
        bool again = seen[number / 8] >> number % 8 & 1;
        seen[number / 8] |= (uint8_t)(1 << number % 8);
        if (!quiet) printf("%zd bytes from %s: seq=%u time=%.3f ms%s\n", n, inet_ntoa(from.sin_addr), number, took,
                           again ? " (again)" : "");
        fflush(stdout);
        if (again) continue;
        received++;
        sum += took;
        if (took < least) least = took;
        if (took > most) most = took;
    }
    printf("\n%lld packets sent, %lld received, %.0f%% lost\n", sent, received, sent ? 100.0 * (sent - received) / sent : 0.0);
    if (received) printf("time min/avg/max = %.3f/%.3f/%.3f ms\n", least, sum / received, most);
    close(fd);
    int bad = cmd_status;
    if (cmd_finish() && !bad) return 2;
    return received ? 0 : bad ? 2 : 1;
}
