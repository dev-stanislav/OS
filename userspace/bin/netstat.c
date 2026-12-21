/* netstat - network connections. */
#include <cmd.h>
#include <minios.h>
#include <netinet/tcp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

static const char help[] =
    "Usage: netstat [-l | -a] [-t] [-u] [-p]\n"
    "List network connections.\n\n"
    "  -l  only servers waiting for connections   -a  both\n"
    "  -t  only TCP   -u  only UDP                -p  with the program\n";

static void print_end(const uint8_t a[4], uint16_t port)
{
    char text[32], number[8] = "*";
    if (port) snprintf(number, sizeof(number), "%u", port);
    if (a[0] | a[1] | a[2] | a[3]) snprintf(text, sizeof(text), "%d.%d.%d.%d:%s", a[0], a[1], a[2], a[3], number);
    else snprintf(text, sizeof(text), "*:%s", number);
    printf(" %-21s", text);
}

int main(int argc, char **argv)
{
    static const char *const states[] = {
        "", "ESTABLISHED", "SYN_SENT", "SYN_RECV", "FIN_WAIT1", "FIN_WAIT2", "TIME_WAIT", "CLOSED", "CLOSE_WAIT",
        "LAST_ACK", "LISTEN", "CLOSING",
    };
    int c;
    bool listening = false, all = false, tcp = false, udp = false, programs = false;
    size_t n = 0, count = 0;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "latupn", "listening:l all:a tcp:t udp:u program:p numeric:n")) != -1) {
        if (c == 'l') listening = true;
        if (c == 'a') all = true;
        if (c == 't') tcp = true;
        if (c == 'u') udp = true;
        if (c == 'p') programs = true;
    }
    if (cmd_optind < argc) cmd_usage("too many arguments");
    struct si_socket *s = minios_sysinfo_list(SYSINFO_SOCKETS, sizeof(*s), 0, &n);
    if (!s) cmd_die(1, "no information about connections");
    struct si_proc *p = programs ? minios_sysinfo_list(SYSINFO_PROCS, sizeof(*p), 0, &count) : NULL;
    printf("Proto Recv-Q Send-Q %-21s %-21s %-11s%s\n", "Local address", "Remote address", "State",
           programs ? " PID/Program" : "");
    for (size_t i = 0; i < n; i++) {
        bool is_tcp = s[i].type == SOCK_STREAM, is_udp = s[i].type == SOCK_DGRAM;
        bool server = is_tcp ? s[i].state == TCP_LISTEN : !s[i].rport;
        if (s[i].family != AF_INET || ((tcp || udp) && !(tcp && is_tcp) && !(udp && is_udp))) continue;
        if (!all && server != listening) continue;
        printf("%-5s %6u %6u", is_tcp ? "tcp" : is_udp ? "udp" : "raw", s[i].rx_queued, s[i].tx_queued);
        print_end(s[i].laddr, s[i].lport);
        print_end(s[i].raddr, s[i].rport);
        printf(programs ? " %-11s" : " %s", is_tcp && s[i].state < CMD_COUNT(states) ? states[s[i].state] : "");
        const char *name = "?";
        for (size_t k = 0; k < count; k++) if (p[k].pid == s[i].pid) name = p[k].name;
        if (programs && s[i].pid) printf(" %d/%s", (int)s[i].pid, name);
        putchar('\n');
    }
    free(s);
    free(p);
    return cmd_finish();
}
