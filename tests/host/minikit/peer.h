// A process with a real Application and a scripted peer that plays the window
// server.
#pragma once

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <minios.h>

#include <map>

#include "core/theme.h"
#include "kit.h"

// Relative: a socket name has at most 107 characters.
inline constexpr const char* socketPath = "build/host/minikit/display";

struct luma_header_only { luma_header h; };
struct Shared {                             // memory of parent and child
    int clicks, menuActions, closed, opened;
    double cpu;
    char title[64], text[256];
    int values[16];
    uint32_t pixels[300 * 200];
};

struct Peer {
    int fd = -1;
    pid_t child = 0;
    Shared* shared;
    struct Mapped { int w, h, stride; const uint32_t* data; size_t size; };
    std::map<uint32_t, Mapped> buffers;
    std::vector<uint8_t> last;              // the message received last
    luma_window_create window = {};
    uint32_t committed = 0;
    std::vector<uint32_t> screen;           // built from the damaged areas only
    int screenW = 0, screenH = 0, commits = 0, damagedPixels = 0;
    std::string menu;
    int memory = -1;                        // descriptor of the last message

    explicit Peer(void (*client)(Shared*))
    {
        shared = static_cast<Shared*>(mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
        unlink(socketPath);
        int listener = socket(AF_UNIX, SOCK_SEQPACKET, 0);
        sockaddr_un a = {};
        a.sun_family = AF_UNIX;
        strcpy(a.sun_path, socketPath);
        CHECK(bind(listener, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0 && listen(listener, 1) == 0);
        fflush(stdout);
        child = fork();
        if (child == 0) {
            close(listener);
            setenv("LUMA_DISPLAY", socketPath, 1);
            checkFailures = 0;
            client(shared);
            fflush(stdout);
            _exit(checkFailures ? 99 : 0);
        }
        fd = accept(listener, nullptr, nullptr);
        close(listener);
    }
    ~Peer()
    {
        for (auto& b : buffers) munmap(const_cast<uint32_t*>(b.second.data), b.second.size);
        if (fd >= 0) close(fd);
        if (memory >= 0) close(memory);
        if (child > 0) kill(child, SIGKILL), waitpid(child, nullptr, 0);
        munmap(shared, sizeof(Shared));
    }
    void raw(const void* data, size_t size) { CHECK(::send(fd, data, size, MSG_NOSIGNAL) == static_cast<ssize_t>(size)); }
    template <class T> void send(const T& m) { raw(&m, sizeof(m)); }
    // With a shared memory object that holds `contents`.
    template <class T> void sendMemory(const T& m, const std::string& contents)
    {
        int memory = minios_shm_create("test", std::max<size_t>(contents.size(), 1));
        CHECK(memory >= 0 && pwrite(memory, contents.data(), contents.size(), 0) == static_cast<ssize_t>(contents.size()));
        iovec v = {const_cast<T*>(&m), sizeof(m)};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
        msghdr h = {};
        h.msg_iov = &v;
        h.msg_iovlen = 1;
        h.msg_control = control;
        h.msg_controllen = sizeof(control);
        cmsghdr* c = CMSG_FIRSTHDR(&h);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &memory, sizeof(int));
        CHECK(sendmsg(fd, &h, MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(m)));
        close(memory);
    }

    // Handles one message; its type, 0 = none within the time.
    int receive(int ms)
    {
        pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, ms) <= 0) return 0;
        last.resize(LUMA_MAX_MESSAGE);
        iovec v = {last.data(), last.size()};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))];
        msghdr m = {};
        m.msg_iov = &v;
        m.msg_iovlen = 1;
        m.msg_control = control;
        m.msg_controllen = sizeof(control);
        ssize_t n = recvmsg(fd, &m, 0);
        if (n <= 0) return 0;
        last.resize(static_cast<size_t>(n));
        int got = -1;
        if (cmsghdr* c = CMSG_FIRSTHDR(&m)) memcpy(&got, CMSG_DATA(c), sizeof(got));
        const auto* h = reinterpret_cast<const luma_header*>(last.data());
        if (h->type == LUMA_WINDOW_CREATE) window = as<luma_window_create>();
        if (h->type == LUMA_SET_MENU) menu.assign(reinterpret_cast<const luma_text*>(last.data())->text, as<luma_text>().length);
        if (h->type == LUMA_BUFFER_CREATE) {
            auto b = as<luma_buffer_create>();
            size_t size = static_cast<size_t>(b.stride) * static_cast<size_t>(b.height);
            void* data = mmap(nullptr, size, PROT_READ, MAP_SHARED, got, 0);
            CHECK(data != MAP_FAILED);
            buffers[b.buffer] = {b.width, b.height, b.stride / 4, static_cast<uint32_t*>(data), size};
        }
        if (h->type == LUMA_BUFFER_DESTROY) {
            auto b = buffers.find(as<luma_buffer>().buffer);
            CHECK(b != buffers.end());
            if (b != buffers.end()) munmap(const_cast<uint32_t*>(b->second.data), b->second.size), buffers.erase(b);
        }
        if (h->type == LUMA_COMMIT) commit();
        if (memory >= 0) close(memory);
        memory = got;
        return h->type;
    }
    template <class T> T as() const
    {
        T t = {};
        CHECK(last.size() >= sizeof(T));
        memcpy(static_cast<void*>(&t), last.data(), std::min(sizeof(T), last.size()));
        return t;
    }
    bool wait(int type, int ms = 5000)
    {
        for (double end = milliseconds() + ms; milliseconds() < end;)
            if (receive(50) == type) return true;
        printf("    message %d did not come\n", type);
        return false;
    }
    void commit()
    {
        const auto* c = reinterpret_cast<const luma_commit*>(last.data());
        CHECK(last.size() >= sizeof(luma_commit) + c->count * sizeof(luma_rect));
        CHECK(buffers.count(c->buffer) == 1);
        CHECK(c->buffer != committed);              // the buffer on screen is never drawn into
        const Mapped& b = buffers[c->buffer];
        std::vector<luma_rect> damage(c->damage, c->damage + c->count);
        if (b.w != screenW || b.h != screenH || !c->count) {
            damage = {{0, 0, b.w, b.h}};
            screenW = b.w, screenH = b.h;
            screen.assign(static_cast<size_t>(b.w * b.h), 0);
        }
        damagedPixels = 0;
        for (const luma_rect& r : damage) {
            CHECK(r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 && r.x + r.w <= b.w && r.y + r.h <= b.h);
            damagedPixels += r.w * r.h;
            for (int y = r.y; y < r.y + r.h; y++)
                memcpy(&screen[static_cast<size_t>(y * b.w + r.x)], b.data + y * b.stride + r.x, static_cast<size_t>(r.w) * 4);
        }
        // Everything outside the damage must be what is already on screen.
        int wrong = 0;
        for (int y = 0; y < b.h; y++) wrong += memcmp(&screen[static_cast<size_t>(y * b.w)], b.data + y * b.stride, static_cast<size_t>(b.w) * 4) != 0;
        CHECK(wrong == 0);
        if (committed && buffers.count(committed)) {
            auto r = message<luma_buffer>(LUMA_BUFFER_RELEASE, window.h.window);
            r.buffer = committed;
            send(r);
        }
        committed = c->buffer;
        commits++;
        if (c->flags & LUMA_COMMIT_FRAME) {
            usleep(2000);
            send(message<luma_frame>(LUMA_FRAME, window.h.window));
        }
    }
    void welcome(float scale = 1)
    {
        CHECK(wait(LUMA_HELLO));
        auto s = message<luma_screen>(LUMA_WELCOME);
        s.version = LUMA_PROTOCOL_VERSION;
        s.client = 1;
        s.width = 1280;
        s.height = 800;
        s.scale = scale;
        s.work = {0, 28, 1280, 700};
        send(s);
    }
    uint32_t serial = 0;
    void configure(int w, int h, uint32_t state = LUMA_STATE_VISIBLE | LUMA_STATE_FOCUSED)
    {
        auto c = message<luma_configure>(LUMA_CONFIGURE, window.h.window);
        c.serial = ++serial;
        c.state = state;
        c.rect = {100, 100, w, h};
        send(c);
    }
    void pointer(int kind, int x, int y, int button = 0)
    {
        auto e = message<luma_pointer>(LUMA_POINTER, window.h.window);
        e.kind = static_cast<uint32_t>(kind);
        e.x = x, e.y = y, e.screen_x = x + 100, e.screen_y = y + 100;
        e.button = static_cast<uint32_t>(button);
        e.clicks = 1;
        send(e);
    }
    void quiet(int ms) { while (receive(ms)) {} }
    int exitCode()
    {
        int status = 0;
        for (int i = 0; i < 500; i++) {
            if (waitpid(child, &status, WNOHANG) == child) {
                child = 0;
                return WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
            }
            receive(0);
            usleep(10000);
        }
        return -1000;
    }
};
