/* The control socket, /Temporary/run/init.sock (SOCK_SEQPACKET).
 *
 * One request per packet, words separated by a blank:
 *     list                 one "service" packet for each service, then "ok"
 *     status NAME          the "service" packet of one service, then "ok"
 *     start|stop|restart NAME       root only
 *     reload               read /System/Config/services again, root only
 *     poweroff|reboot|halt          root and members of wheel
 * The last answer is "ok" or "error TEXT".  A service is described as
 *     service NAME STATE PID SECONDS RESTARTS TEXT
 * SECONDS: how long it has been running; TEXT: how the last run ended or "-". */
#include "init.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define MAX_CLIENTS 8
static int listener = -1;
static struct { int fd; int64_t deadline; } clients[MAX_CLIENTS];

void control_open(void)
{
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", sys_path("/Temporary/run/init.sock"));
    for (int i = 0; i < MAX_CLIENTS; i++) clients[i].fd = -1;
    unlink(a.sun_path);
    listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (listener < 0 || bind(listener, (struct sockaddr *)&a, sizeof(a)) || chmod(a.sun_path, 0666) ||
        listen(listener, 8)) {
        log_alert("no control socket: %s", strerror(errno));
        if (listener >= 0) close(listener);
        listener = -1;
    }
}

int control_poll(struct pollfd *p)
{
    int n = 0;
    if (listener >= 0) p[n++] = (struct pollfd){.fd = listener, .events = POLLIN};
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i].fd >= 0) p[n++] = (struct pollfd){.fd = clients[i].fd, .events = POLLIN};
    return n;
}

/* A client that does not read its answers loses them; init never waits. */
static void reply(int fd, const char *text)
{
    send(fd, text, strlen(text), MSG_NOSIGNAL | MSG_DONTWAIT);
}

static void describe(int fd, const struct service *s)
{
    char text[256], end[64] = "-";
    if (s->ran && s->state != RUNNING && s->state != STOPPING) describe_status(end, s->status);
    long long seconds = s->pid ? (long long)(now_ms() - s->started) / 1000 : 0;
    snprintf(text, sizeof(text), "service %s %s %d %lld %d %s", s->name, state_name(s), (int)s->pid, seconds,
             s->restarts, end);
    reply(fd, text);
}

static void request(int fd, char *text)
{
    struct ucred peer = {.uid = (uid_t)-1};
    socklen_t size = sizeof(peer);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size)) peer.uid = (uid_t)-1;
    char *name = strchr(text, ' ');
    if (name) *name++ = 0;
    enum power power = !strcmp(text, "poweroff") ? POWER_OFF : !strcmp(text, "reboot") ? POWER_RESTART
                     : !strcmp(text, "halt") ? POWER_HALT : POWER_NONE;
    struct service *s = name ? find_service(name) : NULL;
    if (power != POWER_NONE) {
        if (!cmd_is_wheel(peer.uid)) return reply(fd, "error only administrators can do this");
        request_power(power, cmd_uid_name(peer.uid));
        return reply(fd, "ok");
    }
    if (!strcmp(text, "list")) {
        for (int i = 0; i < service_count; i++)
            if (!services[i].removed || services[i].pid) describe(fd, &services[i]);
        return reply(fd, "ok");
    }
    bool change = !strcmp(text, "start") || !strcmp(text, "stop") || !strcmp(text, "restart");
    bool reload = !strcmp(text, "reload");
    if (!change && !reload && strcmp(text, "status")) return reply(fd, "error unknown request");
    if ((change || reload) && peer.uid) return reply(fd, "error only root can do this");
    if (reload) {
        load_services();
        apply_conditions();
        return reply(fd, "ok");
    }
    if (!s) return reply(fd, "error no such service");
    if (!change) return describe(fd, s), reply(fd, "ok");
    s->manual = true;
    log_init("%s: %s requested", s->name, text);
    if (!strcmp(text, "stop")) stop_service(s);
    else if (!strcmp(text, "restart") && s->state == RUNNING) stop_service(s), s->again = s->wanted = true;
    else {
        if (s->state != RUNNING && s->state != STOPPING) s->state = IDLE;
        start_service(s);
    }
    if (s->state == MISSING) reply(fd, "error the program does not exist");
    else reply(fd, "ok");
}

void control_events(const struct pollfd *p, int n)
{
    char text[256];
    int64_t now = now_ms();
    for (int k = 0; k < n; k++) {
        if (!p[k].revents) continue;
        if (p[k].fd == listener) {
            int fd = accept4(listener, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK), slot = -1;
            if (fd < 0) continue;
            for (int i = 0; i < MAX_CLIENTS; i++) if (clients[i].fd < 0) slot = i;
            if (slot < 0) {                     /* the longest silent one goes */
                slot = 0;
                for (int i = 1; i < MAX_CLIENTS; i++) if (clients[i].deadline < clients[slot].deadline) slot = i;
                close(clients[slot].fd);
            }
            clients[slot].fd = fd;
            clients[slot].deadline = now;
            continue;
        }
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].fd != p[k].fd) continue;
            ssize_t got = recv(p[k].fd, text, sizeof(text) - 1, MSG_DONTWAIT);
            if (got < 0 && (errno == EAGAIN || errno == EINTR)) break;
            if (got <= 0) {
                close(clients[i].fd);
                clients[i].fd = -1;
                break;
            }
            text[got] = 0;
            text[strcspn(text, "\n")] = 0;
            clients[i].deadline = now;
            request(p[k].fd, text);
            break;
        }
    }
}
