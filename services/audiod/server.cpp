#include "server.h"

#include <base/files.h>
#include <base/json.h>
#include <base/strings.h>
#include <base/system.h>
#include <fcntl.h>
#include <luma/session.h>
#include <minios.h>
#include <poll.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace audiod {

namespace {

constexpr size_t kMaxConnections = 128, kMaxPerUser = 32, kMaxVolumes = 256;
constexpr uint64_t kSecond = 1000000000u;

// A name from the network of untrusted programs: ends, is UTF-8, one line.
std::string cleanName(const char (&field)[LUMA_AUDIO_NAME])
{
    std::string s(field, strnlen(field, sizeof(field) - 1));
    if (!base::utf8Valid(s))
        for (char& c : s)
            if (uint8_t(c) >= 0x80) c = '?';
    for (char& c : s)
        if (uint8_t(c) < 32 || c == 127) c = ' ';
    return s;
}

void copyName(char (&field)[LUMA_AUDIO_NAME], const std::string& s)
{
    size_t n = std::min(s.size(), sizeof(field) - 1);
    while (n < s.size() && n && (uint8_t(s[n]) & 0xc0) == 0x80) n--;    // whole characters
    memcpy(field, s.data(), n);
}

std::string processName(uint32_t pid)
{
    size_t count = 0;
    auto list = static_cast<si_proc*>(minios_sysinfo_list(SYSINFO_PROCS, sizeof(si_proc), 0, &count));
    std::string name;
    for (size_t i = 0; i < count; i++)
        if (uint32_t(list[i].pid) == pid) {
            char field[LUMA_AUDIO_NAME] = {0};
            memcpy(field, list[i].name, std::min(sizeof(list[i].name), sizeof(field) - 1));
            name = cleanName(field);
        }
    free(list);
    return name.empty() ? "pid " + std::to_string(pid) : name;
}

uint32_t fixed(float v) { return uint32_t(std::clamp(v, 0.0f, 4.0f) * 65536.0f); }

}  // namespace

Server::Server(ServerOptions options) : options_(std::move(options)), engine_(options_.engine)
{
    useSettings(uint32_t(geteuid()));
}

Server::~Server()
{
    for (auto& c : connections_) close(*c);
    if (listener_ >= 0) {
        ::close(listener_);
        unlink(options_.socket.c_str());
    }
    if (session_ >= 0) ::close(session_);
    // The engine's destructor joins the thread, which may still write here.
    if (pipe_[1] >= 0) fcntl(pipe_[1], F_SETFL, O_NONBLOCK);
}

bool Server::listen(std::string* error)
{
    auto fail = [&](const char* what) {
        *error = std::string(what) + ": " + strerror(errno);
        return false;
    };
    if (pipe(pipe_) < 0) return fail("pipe");
    for (int fd : pipe_) {
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        fcntl(fd, F_SETFL, O_NONBLOCK);
    }
    struct sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    if (options_.socket.size() >= sizeof(addr.sun_path)) {
        errno = ENAMETOOLONG;
        return fail(options_.socket.c_str());
    }
    memcpy(addr.sun_path, options_.socket.c_str(), options_.socket.size());
    base::makeDirs(base::pathParent(options_.socket));
    listener_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (listener_ < 0) return fail("socket");
    // Left by an earlier instance.  init runs only one at a time; if another one
    // answers all the same, it keeps its place.
    if (connect(listener_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
        ::close(listener_);
        listener_ = -1;
        errno = EADDRINUSE;
        return fail(options_.socket.c_str());
    }
    ::close(listener_);
    listener_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    unlink(options_.socket.c_str());
    if (listener_ < 0 || bind(listener_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0 ||
        chmod(options_.socket.c_str(), 0666) < 0 || ::listen(listener_, 64) < 0) {
        fail(options_.socket.c_str());
        if (listener_ >= 0) ::close(listener_);
        listener_ = -1;
        return false;
    }
    engine_.probe();
    if (engine_.begin([this] {
            char c = 'n';
            if (::write(pipe_[1], &c, 1) < 0) {}        // full: it is awake anyway
        }))
        return true;
    errno = EAGAIN;
    return fail("thread");
}

void Server::stop()
{
    char c = 'q';
    if (pipe_[1] >= 0 && ::write(pipe_[1], &c, 1) < 0) {}
}

void Server::run()
{
    std::vector<struct pollfd> fds;
    uint64_t notified = 0;
    while (!stop_) {
        fds.clear();
        fds.push_back({pipe_[0], POLLIN, 0});
        fds.push_back({connections_.size() < kMaxConnections ? listener_ : -1, POLLIN, 0});
        fds.push_back({prefs_->watchFd(), POLLIN, 0});
        fds.push_back({session_, POLLIN, 0});
        for (auto& c : connections_) fds.push_back({c->fd, POLLIN, 0});
        uint64_t now = nowNs();
        int timeout = -1;
        bool waiting = false;
        for (auto& c : connections_) waiting |= c->notify;
        if (waiting) timeout = 100;
        if (session_ >= 0 || !lingering_.empty()) timeout = timeout < 0 ? 1000 : timeout;
        if (poll(fds.data(), nfds_t(fds.size()), timeout) < 0 && errno != EINTR) break;

        if (fds[0].revents) {
            char signals[64];
            ssize_t n = ::read(pipe_[0], signals, sizeof(signals));
            bool changed = false;
            for (ssize_t i = 0; i < n; i++) (signals[i] == 'q' ? stop_ : changed) = true;
            std::vector<std::unique_ptr<Stream>> dead;
            {
                Engine::Lock mixer(engine_);
                dead = mixer->takeDead();
            }
            for (auto& s : dead) {
                std::erase_if(lingering_, [&](const Linger& l) { return l.stream == s->id; });
                for (auto& c : connections_)
                    if (c->stream == s->id) {       // broken by its own program
                        c->stream = 0;
                        reply(*c, LUMA_AUDIO_ERROR, -EPROTO);
                        shutdown(c->fd, SHUT_RDWR);
                    }
            }
            if (changed)
                for (auto& c : connections_) c->notify = c->watch;
        }
        if (fds[2].revents && prefs_->reload()) applySettings();
        if (fds[3].revents) readUser();
        now = nowNs();
        if (session_ >= 0 && now - askedAt_ > 2 * kSecond) {        // no answer
            ::close(session_);
            session_ = -1;
        }
        for (size_t i = 0; i + 4 < fds.size(); i++)
            if (fds[i + 4].revents && !receive(*connections_[i])) close(*connections_[i]);
        std::erase_if(connections_, [](auto& c) { return c->fd < 0; });
        if (fds[1].revents) accept();

        for (size_t i = 0; i < lingering_.size();) {
            if (now < lingering_[i].until) {
                i++;
                continue;
            }
            Engine::Lock mixer(engine_);
            if (Stream* s = find(*mixer, lingering_[i].stream)) s->vanish();
            lingering_.erase(lingering_.begin() + long(i));
        }
        // Not more than ten times a second, however much happens.
        if (now - notified >= kSecond / 10) {
            for (auto& c : connections_)
                if (c->notify) reply(*c, LUMA_AUDIO_CHANGED, 0), c->notify = false, notified = now;
        }
    }
}

void Server::accept()
{
    int fd = accept4(listener_, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (fd < 0) return;
    struct ucred peer = {};
    socklen_t size = sizeof(peer);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) < 0) {
        ::close(fd);
        return;
    }
    auto c = std::make_unique<Connection>();
    c->fd = fd, c->uid = uint32_t(peer.uid), c->pid = uint32_t(peer.pid);
    size_t same = 0;
    for (auto& other : connections_) same += other->uid == c->uid;
    if (c->uid && same >= kMaxPerUser) {
        reply(*c, LUMA_AUDIO_ERROR, -EAGAIN);
        ::close(fd);
        return;
    }
    if (c->uid != settingsUid_) askForUser(c->uid);
    connections_.push_back(std::move(c));
}

void Server::reply(Connection& c, uint32_t op, int status, uint32_t value, int fd)
{
    luma_audio_reply r = {op, status, {value, 0}};
    struct iovec part = {&r, sizeof(r)};
    alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {0};
    struct msghdr m = {};
    m.msg_iov = &part, m.msg_iovlen = 1;
    if (fd >= 0) {
        m.msg_control = control, m.msg_controllen = sizeof(control);
        struct cmsghdr* h = CMSG_FIRSTHDR(&m);
        h->cmsg_level = SOL_SOCKET, h->cmsg_type = SCM_RIGHTS, h->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(h), &fd, sizeof(int));
    }
    // A program that does not read its answers misses them.
    if (sendmsg(c.fd, &m, MSG_DONTWAIT | MSG_NOSIGNAL) < 0) {}
}

bool Server::receive(Connection& c)
{
    for (int i = 0; i < 16; i++) {              // then it is somebody else's turn
        union {
            luma_audio_request r;
            char bytes[sizeof(luma_audio_request) + 1];
        } packet;
        // Descriptors that a program sends along are not wanted: without a
        // control buffer the kernel drops them.
        ssize_t n = recv(c.fd, &packet, sizeof(packet), MSG_DONTWAIT);
        if (n < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        if (n == 0) return false;
        int status = -EPROTO;
        if (n == ssize_t(sizeof(packet.r)))
            status = packet.r.version == LUMA_AUDIO_VERSION ? handle(c, packet.r) : -EPROTONOSUPPORT;
        if (status < 0) {
            reply(c, LUMA_AUDIO_ERROR, status);
            return false;
        }
    }
    return true;
}

Stream* Server::find(Mixer& mixer, uint32_t id)
{
    for (auto& s : mixer.streams())
        if (id && s->id == id) return s.get();
    return nullptr;
}

// 0, or the reason to end the connection.  Refusals that a correct program can
// meet are ordinary answers instead.
int Server::handle(Connection& c, const luma_audio_request& r)
{
    switch (r.op) {
    case LUMA_AUDIO_OPEN: {
        int status = open(c, r);
        if (status < 0) reply(c, r.op, status);
        return 0;
    }
    case LUMA_AUDIO_INFO:
        info(c);
        return 0;
    case LUMA_AUDIO_WATCH:
        c.watch = r.value[0] != 0;
        reply(c, r.op, 0);
        return 0;
    case LUMA_AUDIO_APP_VOLUME: {
        std::string app = cleanName(r.app);
        int status = c.uid && r.value[2] != c.uid ? -EPERM : app.empty() || r.value[0] > 100 ? -EINVAL : 0;
        if (!status) {
            AppVolume* v = appVolume(r.value[2], app, true);
            v->volume = r.value[0], v->muted = r.value[1] != 0;
            Engine::Lock mixer(engine_);
            applyAppVolumes(*mixer);
            mixer->changes++;
        }
        reply(c, r.op, status);
        for (auto& other : connections_) other->notify |= other->watch && !status;
        return 0;
    }
    case LUMA_AUDIO_MASTER: {
        int status = c.uid && c.uid != settingsUid_ ? -EPERM : r.value[0] > 100 ? -EINVAL : 0;
        if (!status) {
            Engine::Lock mixer(engine_);
            mixer->setMaster(r.value[0], r.value[1] != 0);
        }
        reply(c, r.op, status);
        for (auto& other : connections_) other->notify |= other->watch && !status;
        return 0;
    }
    default:
        break;
    }
    Engine::Lock mixer(engine_);
    Stream* s = find(*mixer, c.stream);
    if (!s) return -EBADF;
    switch (r.op) {
    case LUMA_AUDIO_START: s->start(); break;
    case LUMA_AUDIO_PAUSE: s->pause(); break;
    case LUMA_AUDIO_FLUSH: s->flush(r.value[0]); break;
    case LUMA_AUDIO_DRAIN:
        s->drain();
        std::erase_if(lingering_, [&](const Linger& l) { return l.stream == s->id; });
        if (r.value[0]) lingering_.push_back({s->id, UINT64_MAX});  // from the end of the connection
        break;
    case LUMA_AUDIO_VOLUME: s->volume = volumeGain(r.value[0]); break;
    case LUMA_AUDIO_TITLE: s->title = cleanName(r.title); break;
    default: return -EPROTO;
    }
    mixer->changes++;
    engine_.wake();
    return 0;
}

int Server::open(Connection& c, const luma_audio_request& r)
{
    uint32_t rate = r.value[0], channels = r.value[1], format = r.value[2], frames = r.value[3];
    if (c.stream) return -EBUSY;
    if (rate < LUMA_AUDIO_MIN_RATE || rate > LUMA_AUDIO_MAX_RATE || channels < 1 || channels > 2 ||
        (format != LUMA_AUDIO_S16 && format != LUMA_AUDIO_F32) || !frames ||
        frames > LUMA_AUDIO_MAX_RING || r.value[4] > 100)
        return -EINVAL;
    {
        // Lingering streams have no connection any more, but count.
        Engine::Lock mixer(engine_);
        size_t same = 0;
        for (auto& s : mixer->streams()) same += s->uid == c.uid;
        if (mixer->streams().size() >= kMaxConnections || (c.uid && same >= kMaxPerUser)) return -EAGAIN;
    }
    auto s = std::make_unique<Stream>();
    s->ring = SharedRing::create(rate, channels, format, frames);
    if (!s->ring) return -ENOMEM;
    s->id = nextId_++;
    if (!nextId_) nextId_ = 1;
    s->uid = c.uid, s->pid = c.pid;
    s->rate = rate, s->channels = channels;
    s->app = cleanName(r.app);
    if (s->app.empty()) s->app = processName(c.pid);
    s->title = cleanName(r.title);
    s->volume = volumeGain(r.value[4]);
    s->socket = c.fd;
    if (AppVolume* v = appVolume(s->uid, s->app, false)) s->appVolume = v->muted ? 0 : volumeGain(v->volume);
    int fd = s->ring->releaseFd();
    uint32_t capacity = s->ring->capacity();
    c.stream = s->id;
    {
        Engine::Lock mixer(engine_);
        mixer->streams().push_back(std::move(s));
        mixer->changes++;
    }
    reply(c, r.op, 0, capacity, fd);
    ::close(fd);
    return 0;
}

void Server::close(Connection& c)
{
    if (c.fd < 0) return;
    if (c.stream) {
        Engine::Lock mixer(engine_);
        if (Stream* s = find(*mixer, c.stream)) {
            auto l = std::find_if(lingering_.begin(), lingering_.end(),
                                  [&](const Linger& x) { return x.stream == s->id; });
            if (l != lingering_.end() && s->state() != LUMA_AUDIO_FINISHED) {
                s->socket = -1;
                l->until = nowNs() + 10 * kSecond;
                s->start();                     // paused forever is not finishing
            } else {
                s->vanish();
            }
        }
        engine_.wake();
        c.stream = 0;
    }
    ::close(c.fd);
    c.fd = -1;
}

void Server::info(Connection& c)
{
    engine_.probe();
    EngineStatus e = engine_.status();
    struct Packet {
        luma_audio_reply reply;
        luma_audio_info info;
        luma_audio_app apps[LUMA_AUDIO_MAX_APPS];
    };
    auto p = std::make_unique<Packet>();        // value-initialised: no old memory leaks out
    p->reply.op = LUMA_AUDIO_INFO;
    luma_audio_info& i = p->info;
    i.version = LUMA_AUDIO_VERSION;
    i.device = e.device;
    copyName(i.name, e.name);
    i.open = e.open;
    i.rate = uint32_t(e.rate), i.channels = uint32_t(e.channels);
    i.delay_us = e.delayUs;
    i.settings_uid = settingsUid_;
    i.app_size = sizeof(luma_audio_app);
    {
        Engine::Lock mixer(engine_);
        i.volume = mixer->masterVolume(), i.muted = mixer->masterMuted();
        for (int k = 0; k < 2; k++) i.peak[k] = fixed(mixer->peak[k]);
        for (auto& s : mixer->streams()) {
            if (c.uid && s->uid != c.uid) continue;
            luma_audio_app* a = nullptr;
            std::string name = s->app;
            for (uint32_t k = 0; k < i.apps && !a; k++)
                if (p->apps[k].uid == s->uid && name == p->apps[k].app) a = &p->apps[k];
            if (!a) {
                if (i.apps == LUMA_AUDIO_MAX_APPS) continue;
                a = &p->apps[i.apps++];
                copyName(a->app, name);
                a->uid = s->uid;
                AppVolume* v = appVolume(s->uid, name, false);
                a->volume = v ? v->volume : 100, a->muted = v && v->muted;
            }
            memset(a->title, 0, sizeof(a->title));
            copyName(a->title, s->title);
            a->pid = s->pid;
            a->streams++;
            a->playing |= s->state() == LUMA_AUDIO_PLAYING || s->state() == LUMA_AUDIO_DRAINING;
            for (int k = 0; k < 2; k++) a->peak[k] = std::max(a->peak[k], fixed(s->peak[k]));
        }
    }
    size_t size = offsetof(Packet, apps) + i.apps * sizeof(luma_audio_app);
    if (send(c.fd, p.get(), size, MSG_DONTWAIT | MSG_NOSIGNAL) < 0) {}
}

// ---------------------------------------------------------------------------
Server::AppVolume* Server::appVolume(uint32_t uid, const std::string& app, bool create)
{
    for (auto& v : volumes_)
        if (v.uid == uid && v.app == app) return &v;
    if (!create) return nullptr;
    if (volumes_.size() >= kMaxVolumes) volumes_.erase(volumes_.begin());
    volumes_.push_back({uid, app, 100, false});
    return &volumes_.back();
}

void Server::applyAppVolumes(Mixer& mixer)
{
    for (auto& s : mixer.streams()) {
        AppVolume* v = appVolume(s->uid, s->app, false);
        s->appVolume = !v ? 1 : v->muted ? 0 : volumeGain(v->volume);
    }
}

// The login window knows who owns the session.  Without one (text console) the
// user who connects takes over the settings.
void Server::askForUser(uint32_t hint)
{
    uint64_t now = nowNs();
    if (session_ >= 0 || (askedAt_ && now - askedAt_ < kSecond)) return;
    askedAt_ = now;
    struct sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    std::string path = base::rootPath(LUMA_SESSION_SOCKET);
    int fd = path.size() < sizeof(addr.sun_path)
        ? socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0) : -1;
    if (fd >= 0) memcpy(addr.sun_path, path.c_str(), path.size());
    static const char question[] = "{\"op\":\"status\"}";
    if (fd < 0 || connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0 ||
        send(fd, question, sizeof(question) - 1, MSG_NOSIGNAL | MSG_DONTWAIT) < 0) {
        bool none = errno == ENOENT || errno == ECONNREFUSED || errno == ENOTDIR;
        if (fd >= 0) ::close(fd);
        askedAt_ = 0;
        if (hint && none) useSettings(hint);    // root's own sounds change nothing
        return;
    }
    session_ = fd;
}

void Server::readUser()
{
    char text[4096];
    ssize_t n = recv(session_, text, sizeof(text), MSG_DONTWAIT);
    ::close(session_);
    session_ = -1;
    base::Json answer;
    std::string name;
    if (n > 0 && base::Json::parse(std::string_view(text, size_t(n)), &answer)) name = answer["user"].asString();
    struct passwd* user = name.empty() ? nullptr : getpwnam(name.c_str());
    if (user) useSettings(uint32_t(user->pw_uid));
}

void Server::useSettings(uint32_t uid)
{
    if (prefs_ && uid == settingsUid_) return;
    std::string home;
    // $HOME counts for our own user, which matters only in tests.
    if (uid == uint32_t(geteuid())) home = base::homeDir();
    else if (struct passwd* user = getpwuid(uid)) home = user->pw_dir;
    if (home.empty()) return;
    settingsUid_ = uid;
    prefs_ = std::make_unique<base::Prefs>("sound", home);
    applySettings();
}

void Server::applySettings()
{
    int volume = std::clamp(prefs_->getInt("volume", 70), 0, 100);
    bool muted = prefs_->getBool("muted", false);
    Engine::Lock mixer(engine_);
    mixer->setMaster(uint32_t(volume), muted);
    engine_.wake();
}

}  // namespace audiod
