#include "client.h"

#include <audio/audio.h>
#include <base/files.h>
#include <minios.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace audio {

static pthread_mutex_t nameMutex = PTHREAD_MUTEX_INITIALIZER;
static char appName[LUMA_AUDIO_NAME];

uint64_t monotonicNs()
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000000u + uint64_t(t.tv_nsec);
}

void setText(char (&field)[LUMA_AUDIO_NAME], const std::string& text)
{
    size_t n = std::min(text.size(), sizeof(field) - 1);
    while (n < text.size() && n && (uint8_t(text[n]) & 0xc0) == 0x80) n--;      // whole characters
    memset(field, 0, sizeof(field));
    memcpy(field, text.data(), n);
}

void setApplication(const std::string& id)
{
    pthread_mutex_lock(&nameMutex);
    setText(appName, id);
    pthread_mutex_unlock(&nameMutex);
}

std::string applicationName()
{
    pthread_mutex_lock(&nameMutex);
    std::string s = appName;
    pthread_mutex_unlock(&nameMutex);
    return s;
}

bool Connection::open(std::string* error)
{
    close();
    struct sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    std::string path = base::rootPath(LUMA_AUDIO_SOCKET);
    if (path.size() >= sizeof(addr.sun_path)) {
        if (error) *error = "The path of the sound service is too long";
        return false;
    }
    memcpy(addr.sun_path, path.c_str(), path.size());
    fd_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd_ >= 0 && !connect(fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr))) return true;
    if (error) *error = errno == ENOENT || errno == ECONNREFUSED
        ? std::string("The sound service is not running")
        : std::string("Cannot reach the sound service: ") + strerror(errno);
    close();
    return false;
}

void Connection::close()
{
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    changed = false;
}

bool Connection::send(luma_audio_request& request)
{
    request.version = LUMA_AUDIO_VERSION;
    // The service always reads; a queue that stays full means that it hangs.
    for (int tries = 0; fd_ >= 0 && tries < 3;) {
        if (::send(fd_, &request, sizeof(request), MSG_NOSIGNAL | MSG_DONTWAIT) >= 0) return true;
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != ENOBUFS) return false;
        struct pollfd p = {fd_, POLLOUT, 0};
        poll(&p, 1, 100);
        tries++;
    }
    return false;
}

bool Connection::send(uint32_t op, uint32_t a, uint32_t b, uint32_t c)
{
    luma_audio_request r = {};
    r.op = op, r.value[0] = a, r.value[1] = b, r.value[2] = c;
    return send(r);
}

long Connection::answer(uint32_t op, void* buffer, size_t size, int* descriptor)
{
    uint64_t deadline = monotonicNs() + 3000000000u;
    for (;;) {
        uint64_t now = monotonicNs();
        if (fd_ < 0) return -ENOTCONN;
        if (now >= deadline) return -ETIMEDOUT;
        struct pollfd p = {fd_, POLLIN, 0};
        if (poll(&p, 1, int((deadline - now) / 1000000) + 1) <= 0) continue;
        struct iovec part = {buffer, size};
        alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))];
        struct msghdr m = {};
        m.msg_iov = &part, m.msg_iovlen = 1;
        m.msg_control = control, m.msg_controllen = sizeof(control);
        ssize_t n = recvmsg(fd_, &m, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (n <= 0) return n ? -errno : -ECONNRESET;
        int fd = -1;
        for (struct cmsghdr* h = CMSG_FIRSTHDR(&m); h; h = CMSG_NXTHDR(&m, h))
            if (h->cmsg_level == SOL_SOCKET && h->cmsg_type == SCM_RIGHTS && h->cmsg_len >= CMSG_LEN(sizeof(int)))
                memcpy(&fd, CMSG_DATA(h), sizeof(int));
        luma_audio_reply r;
        if (size_t(n) < sizeof(r)) return -EPROTO;
        memcpy(&r, buffer, sizeof(r));
        if (r.op == op && descriptor) *descriptor = fd;
        else if (fd >= 0) ::close(fd);
        if (r.op == op) return n;
        if (r.op == LUMA_AUDIO_ERROR) return r.status < 0 ? r.status : -EPROTO;
        if (r.op == LUMA_AUDIO_CHANGED) changed = true;
    }
}

int Connection::event()
{
    luma_audio_reply r;
    for (;;) {
        ssize_t n = recv(fd_, &r, sizeof(r), MSG_DONTWAIT);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
        if (n < ssize_t(sizeof(r)) || r.op == LUMA_AUDIO_ERROR) return -1;
        return int(r.op);
    }
}

}  // namespace audio
