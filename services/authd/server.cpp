#include "authd.h"

#include <base/files.h>
#include <base/strings.h>

#include <minios/socket.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace authd {
namespace {

// Users cannot use up what the login window needs.
constexpr int kPerUser = 8, kUsers = 24, kAll = 40;

struct Server {
    explicit Server(Authority& a) : authority(a) {}
    Authority& authority;
    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    std::map<uid_t, int> connections;
    int total = 0, references = 1;              // the accepting thread and each connection
};
void release(Server* server)
{
    bool last;
    {
        Lock lock(&server->mutex);
        last = --server->references == 0;
    }
    if (last) delete server;
}

struct Connection {
    Server* server;
    int fd;
    Caller caller;

    bool sendJson(const Json& message)
    {
        std::string text = message.dump();
        return send(fd, text.data(), text.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(text.size());
    }

    void run()
    {
        std::string text;
        text.reserve(kMaxMessage + 1);
        for (;;) {
            text.resize(kMaxMessage + 1);
            struct iovec part = {text.data(), text.size()};
            struct msghdr message = {};
            message.msg_iov = &part;
            message.msg_iovlen = 1;
            ssize_t n = recvmsg(fd, &message, MSG_CMSG_CLOEXEC);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            text.resize(static_cast<size_t>(n));        // more than kMaxMessage is refused
            Json answer = server->authority.handle(caller, &text, [this](const Json& p) { sendJson(p); });
            if (sendJson(answer)) continue;
            if (errno != EMSGSIZE || !sendJson(failed(TEXT("The answer is too long.")))) break;
        }
    }
    static void* threadMain(void* argument)
    {
        auto* self = static_cast<Connection*>(argument);
        self->run();
        close(self->fd);
        {
            Lock lock(&self->server->mutex);
            self->server->total--;
            if (--self->server->connections[self->caller.uid] == 0) self->server->connections.erase(self->caller.uid);
        }
        release(self->server);
        delete self;
        return nullptr;
    }
};

void accept(Server* server, int listener)
{
    int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
    if (fd < 0) {
        // Out of descriptors or memory: the connection stays pending, so do not spin.
        if (errno != EINTR && errno != EAGAIN && errno != ECONNABORTED) usleep(100000);
        return;
    }
    struct ucred peer = {};
    socklen_t size = sizeof(peer);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) < 0 || size != sizeof(peer)) {
        close(fd);
        return;
    }
    // A client that does not read must not hold a request for ever.
    struct timeval patience = {10, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &patience, sizeof(patience));
    {
        Lock lock(&server->mutex);
        bool full = peer.uid ? server->connections[peer.uid] >= kPerUser || server->total >= kUsers : server->total >= kAll;
        if (full) {
            base::logError("too many connections, uid %u is refused", static_cast<unsigned>(peer.uid));
            close(fd);
            return;
        }
        server->connections[peer.uid]++;
        server->total++;
        server->references++;
    }
    auto* connection = new Connection{server, fd, {}};
    connection->caller.uid = peer.uid;
    connection->caller.gid = peer.gid;
    connection->caller.pid = peer.pid;
    Account account;
    if (findAccount(peer.uid, &account)) connection->caller.name = account.name;
    pthread_t thread;
    if (int error = pthread_create(&thread, nullptr, Connection::threadMain, connection)) {
        base::logError("no thread for a connection: %s", std::strerror(error));
        Lock lock(&server->mutex);
        server->total--;
        server->references--;
        if (--server->connections[peer.uid] == 0) server->connections.erase(peer.uid);
        close(fd);
        delete connection;
        return;
    }
    pthread_detach(thread);
}

}  // namespace

bool serve(Authority& authority, const std::string& path, int stop)
{
    std::string directory = base::pathParent(path);
    struct stat st;
    // Nobody else may be able to replace the socket.
    if (!base::makeDirs(directory) || lstat(directory.c_str(), &st) < 0) return false;
    if (!S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 022 && !(st.st_mode & S_ISVTX))) {
        errno = EPERM;
        return false;
    }
    struct sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) {
        errno = ENAMETOOLONG;
        return false;
    }
    std::memcpy(address.sun_path, path.c_str(), path.size());
    int listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (listener < 0) return false;
    unlink(path.c_str());
    if (bind(listener, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) < 0 ||
        chmod(path.c_str(), 0666) < 0 || listen(listener, 16) < 0) {
        int error = errno;
        close(listener);
        errno = error;
        return false;
    }
    base::logInfo("ready");
    auto* server = new Server(authority);
    for (;;) {
        struct pollfd polls[2] = {{listener, POLLIN, 0}, {stop, POLLIN, 0}};
        int n = poll(polls, stop >= 0 ? 2 : 1, -1);
        if (n < 0 && errno != EINTR) break;
        if (n <= 0) continue;
        if (stop >= 0 && polls[1].revents) break;
        if (polls[0].revents) accept(server, listener);
    }
    close(listener);
    unlink(path.c_str());
    release(server);
    return true;
}

}  // namespace authd
