// TCP and TLS connections, and the pool of kept ones.
#include "internal.h"

#include <tls/tls.h>

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

namespace http::detail {

namespace {

class TcpStream : public Stream {
public:
    TcpStream(int fd, Control* control) : fd_(fd), control_(control) {}
    ~TcpStream() override { close(fd_); }
    ssize_t read(void* buf, size_t size) override {
        for (;;) {
            ssize_t n = recv(fd_, buf, size, MSG_DONTWAIT);
            if (n >= 0) return n;
            if (errno == EINTR) continue;
            if (errno != EAGAIN || waitFor(fd_, POLLIN, control_->timeoutMs, control_) < 0) return -1;
        }
    }
    bool write(const void* data, size_t size) override {
        const char* p = (const char*)data;
        while (size) {
            ssize_t n = send(fd_, p, size, MSG_DONTWAIT | MSG_NOSIGNAL);
            if (n > 0) {
                p += n;
                size -= (size_t)n;
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && errno != EAGAIN) return false;
            // A server that already answered may never read the rest.
            if (waitFor(fd_, POLLOUT | POLLIN, control_->timeoutMs, control_) < 0) return false;
            pollfd p2 = {fd_, POLLIN | POLLOUT, 0};
            if (poll(&p2, 1, 0) > 0 && !(p2.revents & POLLOUT)) {
                errno = EPIPE;
                return false;
            }
        }
        return true;
    }
    bool idle() override {
        pollfd p = {fd_, POLLIN, 0};
        return poll(&p, 1, 0) == 0;
    }
    void setControl(Control* control) override { control_ = control; }
private:
    int fd_;
    Control* control_;
};

class TlsStream : public Stream {
public:
    explicit TlsStream(tls* t) : tls_(t) {
        cipher = tls_cipher(t);
        subject = tls_subject(t);
        issuer = tls_issuer(t);
    }
    ~TlsStream() override { tls_close(tls_); }
    ssize_t read(void* buf, size_t size) override { return checked(tls_read(tls_, buf, size)); }
    bool write(const void* data, size_t size) override {
        return checked(tls_write(tls_, data, size)) == (ssize_t)size;
    }
    bool idle() override { return tls_idle(tls_); }
    void setControl(Control* control) override {
        control_ = control;
        tls_options options = optionsFor(control);
        tls_set_options(tls_, &options);
    }
    static tls_options optionsFor(Control* control) {
        tls_options options = {};
        options.timeout_ms = control ? control->timeoutMs : 1000;
        options.keep_waiting = control ? keepWaiting : nullptr;
        options.context = control;
        return options;
    }
private:
    static bool keepWaiting(void* context) { return ((Control*)context)->keepGoing(); }
    // libtls reports ECANCELED whenever the callback stopped it; the deadline
    // is one of the reasons.
    ssize_t checked(ssize_t n) {
        if (n < 0 && errno == ECANCELED && control_ && control_->deadline && nowMs() >= control_->deadline)
            errno = ETIMEDOUT;
        return n;
    }
    tls* tls_;
    Control* control_ = nullptr;
};

int connectTo(const sockaddr* address, socklen_t length, int family, int timeoutMs, Control* control) {
    int fd = socket(family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    int error = 0;
    if (connect(fd, address, length) < 0) {
        error = errno;
        if (error == EINPROGRESS || error == EINTR) {
            socklen_t size = sizeof(error);
            if (waitFor(fd, POLLOUT, timeoutMs, control) < 0 ||
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0)
                error = errno;
        }
    }
    if (error) {
        close(fd);
        errno = error;
        return -1;
    }
    int on = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    return fd;
}

struct Idle {
    std::string key;
    std::unique_ptr<Stream> stream;
    int64_t until;
};
pthread_mutex_t poolLock = PTHREAD_MUTEX_INITIALIZER;
constexpr size_t kMaxIdle = 24, kMaxIdlePerHost = 6;
std::vector<Idle>& pool() {
    // Never destroyed: other threads may still run while the program exits.
    static std::vector<Idle>* list = new std::vector<Idle>;
    return *list;
}
std::string poolKey(const Url& url) {
    return url.scheme + "|" + url.host + "|" + std::to_string(url.effectivePort());
}

}  // namespace

std::unique_ptr<Stream> openConnection(const Url& url, Control* control, const Trace& trace,
                                       Failure* failure) {
    const std::string where = url.host + " port " + std::to_string(url.effectivePort());
    addrinfo hints = {}, *list = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICSERV;
    std::string name = url.host;
    if (name.front() == '[') name = name.substr(1, name.size() - 2);
    int code = getaddrinfo(name.c_str(), std::to_string(url.effectivePort()).c_str(), &hints, &list);
    if (code) {
        failure->set(ErrorKind::Resolve, code == EAI_AGAIN || code == EAI_FAIL || code == EAI_SYSTEM
            ? "The name server gave no answer for " + url.host + ". Check the network connection"
            : "The host " + url.host + " was not found");
        return nullptr;
    }
    int addresses = 0, fd = -1, error = EHOSTUNREACH;
    for (addrinfo* a = list; a; a = a->ai_next) addresses++;
    const int64_t end = nowMs() + control->timeoutMs;
    for (addrinfo* a = list; a && fd < 0; a = a->ai_next, addresses--) {
        char text[INET_ADDRSTRLEN] = "?";
        if (a->ai_family == AF_INET)
            inet_ntop(AF_INET, &((sockaddr_in*)(void*)a->ai_addr)->sin_addr, text, sizeof(text));
        // One dead address must not use up the time of the others.
        int64_t left = end - nowMs();
        int64_t share = addresses > 1 ? left / addresses : left;
        if (share < 1000) share = left < 1000 ? left : 1000;
        fd = connectTo(a->ai_addr, a->ai_addrlen, a->ai_family, (int)(share > 0 ? share : 1), control);
        if (trace && fd >= 0) trace('*', "Connected to " + url.host + " (" + text + ") port " +
                                    std::to_string(url.effectivePort()));
        if (fd >= 0) break;
        error = errno;
        if (trace) trace('*', std::string("No connection to ") + text + ": " + strerror(error));
        if (error == ECANCELED || (control->deadline && nowMs() >= control->deadline)) break;
    }
    freeaddrinfo(list);
    if (fd < 0) {
        if (error == ECANCELED) failure->set(ErrorKind::Cancelled, "Cancelled");
        else if (error == ETIMEDOUT)
            failure->set(ErrorKind::Timeout, "No answer from " + where);
        else
            failure->set(ErrorKind::Connect, "No connection to " + where + ": " + strerror(error));
        return nullptr;
    }
    if (url.scheme != "https") return std::unique_ptr<Stream>(new TcpStream(fd, control));

    char reason[512];
    tls_options options = TlsStream::optionsFor(control);
    tls* t = tls_connect_with(fd, url.host.c_str(), &options, reason, sizeof(reason));
    if (!t) {
        ErrorKind kind = errno == EACCES || errno == ENOENT ? ErrorKind::Certificate
                       : errno == ETIMEDOUT ? ErrorKind::Timeout
                       : errno != ECANCELED ? ErrorKind::Tls
                       : control->deadline && nowMs() >= control->deadline ? ErrorKind::Timeout
                                                                          : ErrorKind::Cancelled;
        failure->set(kind, kind == ErrorKind::Timeout ? "No answer from " + where : std::string(reason));
        return nullptr;
    }
    std::unique_ptr<Stream> stream(new TlsStream(t));
    stream->setControl(control);
    if (trace) {
        trace('*', stream->cipher);
        trace('*', "Server certificate: " + stream->subject);
        trace('*', "Issued by: " + stream->issuer);
    }
    return stream;
}

std::unique_ptr<Stream> takeConnection(const Url& url) {
    const std::string key = poolKey(url);
    std::unique_ptr<Stream> found;
    std::vector<Idle> dead;                     // closed after the lock is released
    pthread_mutex_lock(&poolLock);
    std::vector<Idle>& list = pool();
    const int64_t now = nowMs();
    for (size_t i = list.size(); i-- > 0;) {    // the most recent one first
        bool wanted = !found && list[i].key == key;
        if (list[i].until > now && !wanted) continue;
        Idle entry = std::move(list[i]);
        list.erase(list.begin() + (ptrdiff_t)i);
        // Readable means closed by the server (or confused): useless.
        if (wanted && entry.until > now && entry.stream->idle()) found = std::move(entry.stream);
        else dead.push_back(std::move(entry));
    }
    pthread_mutex_unlock(&poolLock);
    return found;
}

void keepConnection(const Url& url, std::unique_ptr<Stream> stream, int seconds) {
    const std::string key = poolKey(url);
    stream->setControl(nullptr);
    std::vector<Idle> dead;
    pthread_mutex_lock(&poolLock);
    std::vector<Idle>& list = pool();
    size_t same = 0;
    for (const Idle& entry : list) same += entry.key == key;
    if (list.size() >= kMaxIdle || same >= kMaxIdlePerHost) {
        size_t oldest = 0;
        while (same >= kMaxIdlePerHost && list[oldest].key != key) oldest++;
        dead.push_back(std::move(list[oldest]));
        list.erase(list.begin() + (ptrdiff_t)oldest);
    }
    list.push_back(Idle{key, std::move(stream), nowMs() + (int64_t)seconds * 1000});
    pthread_mutex_unlock(&poolLock);
}

}  // namespace http::detail

void http::closeIdleConnections() {
    std::vector<detail::Idle> dead;
    pthread_mutex_lock(&detail::poolLock);
    dead.swap(detail::pool());
    pthread_mutex_unlock(&detail::poolLock);
}
