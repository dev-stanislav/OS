// A real Application in a child process, talking to a scripted peer that plays
// the window server: exact messages, broken messages, a lost connection.
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <map>

#include "core/theme.h"
#include "kit.h"

namespace {

// Relative: a socket name has at most 107 characters.
constexpr const char* socketPath = "build/host/minikit/display";

struct luma_header_only { luma_header h; };
struct Shared {                             // memory of parent and child
    int clicks, menuActions, closed, opened;
    double cpu;
    char title[64];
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
        if (child > 0) kill(child, SIGKILL), waitpid(child, nullptr, 0);
        munmap(shared, sizeof(Shared));
    }
    void raw(const void* data, size_t size) { CHECK(::send(fd, data, size, MSG_NOSIGNAL) == static_cast<ssize_t>(size)); }
    template <class T> void send(const T& m) { raw(&m, sizeof(m)); }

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
        if (got >= 0) close(got);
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

// The application of these tests.
void client(Shared* shared)
{
    static Shared* s;
    s = shared;
    Application app("example", 0, nullptr);
    applyTheme({});
    app.onLaunch = [] {
        auto* w = Window::create({.title = "Example", .size = {300, 200}, .minSize = {10, 10}, .style = WindowStyle::Standard});
        auto* all = w->setContent<VStack>(8.0f, Insets(16));
        auto* label = all->add<Label>("Not clicked");
        auto* b = all->add<Button>("Click", [label] {
            label->setText("Clicked " + std::to_string(++s->clicks));
        });
        b->layout.align = Align::Start;
        b->layout.alignSet = true;
        all->add<TextField>("text")->tooltip = "tip";
        all->add<ScrollView>()->setContent<Label>("Long\ntext\nin\na\nscroll\nview\nwith\nlines");
        w->onResize = [w] { snprintf(s->title, sizeof(s->title), "%gx%g", static_cast<double>(w->size().w), static_cast<double>(w->size().h)); };
        w->onClosed = [w] {
            s->closed++;
            Image i = w->snapshot();
            if (i.width() == 300 && i.height() == 200)
                for (int y = 0; y < 200; y++) memcpy(s->pixels + y * 300, i.surface()->pixels + y * i.surface()->stride, 300 * 4);
        };
        w->show();
    };
    app.onOpen = [](const std::vector<std::string>& files) { s->opened += static_cast<int>(files.size()); };
    app.setMenus({MenuItem("Test", {MenuItem("Count", [] { s->menuActions++; }, "Ctrl+K"),
                                    MenuItem("Off", [] { s->menuActions += 100; }).enableIf([] { return false; })})});
    startTimer(1, false, [] {});
    int code = app.run();
    rusage u;
    getrusage(RUSAGE_SELF, &u);
    s->cpu = static_cast<double>(u.ru_utime.tv_sec) * 1000 + static_cast<double>(u.ru_utime.tv_usec) / 1000;
    if (code) _exit(code);
}

}  // namespace

TEST(protocol_drawing_and_input)
{
    Peer p(client);
    p.welcome();
    CHECK(p.wait(LUMA_WINDOW_CREATE));
    EQUAL(p.window.rect.w, 300);
    EQUAL(p.window.min_w, 10);
    EQUAL(std::string(p.window.title), std::string("Example"));
    p.configure(300, 200);
    CHECK(p.wait(LUMA_COMMIT));
    EQUAL(p.screenW, 300);
    p.quiet(200);
    // Idle: nothing is drawn, nothing is sent.
    int before = p.commits;
    p.quiet(500);
    EQUAL(p.commits, before);
    // Clicks change a small part of the window.
    for (int i = 0; i < 5; i++) {
        p.pointer(LUMA_POINTER_MOVE, 40, 38 + 16 + 20 + 8 + 14);
        p.pointer(LUMA_POINTER_DOWN, 40, 38 + 16 + 20 + 8 + 14, 1);
        p.pointer(LUMA_POINTER_UP, 40, 38 + 16 + 20 + 8 + 14, 1);
        p.quiet(150);
        CHECK(p.damagedPixels < 300 * 200 / 2);
    }
    EQUAL(p.shared->clicks, 5);
    CHECK(p.commits > before);
    CHECK(p.buffers.size() <= 3);
    // The buffer that was built from partial updates equals a complete drawing.
    p.pointer(LUMA_POINTER_LEAVE, 0, 0);
    p.quiet(300);
    p.send(message<luma_header_only>(LUMA_CLOSE, p.window.h.window));
    EQUAL(p.exitCode(), 0);
    EQUAL(p.shared->closed, 1);
    int wrong = 0;
    for (int i = 0; i < 300 * 200; i++) wrong += p.screen[static_cast<size_t>(i)] != p.shared->pixels[i];
    EQUAL(wrong, 0);
}

TEST(protocol_resize_and_menus)
{
    Peer p(client);
    p.welcome(1.5f);
    CHECK(p.wait(LUMA_WINDOW_CREATE));
    EQUAL(p.window.rect.w, 450);
    for (int i = 0; i < 40; i++) p.configure(450 + i * 7, 300 + i * 3);
    p.quiet(300);
    EQUAL(p.screenW, 450 + 39 * 7);
    EQUAL(p.screenH, 300 + 39 * 3);
    p.configure(1, 1);
    p.quiet(100);
    p.configure(0, 0);
    p.quiet(100);
    p.configure(300, 200);
    p.quiet(200);
    EQUAL(p.screenW, 300);
    // Another scale on the fly.
    auto s = message<luma_screen>(LUMA_SCREEN);
    s.width = 1280, s.height = 800, s.scale = 1;
    p.send(s);
    p.quiet(200);
    CHECK(p.menu.find("1\t") != std::string::npos);
    size_t at = p.menu.find("Ctrl+K");
    CHECK(at != std::string::npos);
    size_t line = p.menu.rfind('\n', at) + 1;
    int depth = -1;
    unsigned id = 0;
    CHECK(sscanf(p.menu.c_str() + line, "%d\t%u", &depth, &id) == 2);
    EQUAL(depth, 1);
    auto v = message<luma_value>(LUMA_MENU_ACTION);
    for (unsigned i : {id, id + 1, 0u, 99999u}) v.value = i, p.send(v);    // "Off" and unknown ones do nothing
    p.quiet(100);
    EQUAL(p.shared->menuActions, 1);
    p.send(message<luma_header_only>(LUMA_QUIT));
    EQUAL(p.exitCode(), 0);
}

TEST(protocol_lost_connection)
{
    Peer p(client);
    p.welcome();
    p.wait(LUMA_WINDOW_CREATE);
    p.configure(300, 200);
    p.wait(LUMA_COMMIT);
    shutdown(p.fd, SHUT_RDWR);
    EQUAL(p.exitCode(), 1);
    // Already lost before the greeting.
    Peer q(client);
    shutdown(q.fd, SHUT_RDWR);
    EQUAL(q.exitCode(), 1);
}

TEST(protocol_garbage)
{
    Peer p(client);
    p.welcome();
    CHECK(p.wait(LUMA_WINDOW_CREATE));
    p.configure(300, 200);
    CHECK(p.wait(LUMA_COMMIT));
    srand(1);
    static const int interesting[] = {0, 1, 2, 3, 27, 100, -1, 0x7fffffff, INT32_MIN, 0x7f800000, 0x7fc00000, 0x3f800000};
    for (int i = 0; i < 4000; i++) {
        uint32_t words[160];
        for (uint32_t& w : words) w = rand() % 3 ? static_cast<uint32_t>(interesting[rand() % 12]) : static_cast<uint32_t>(rand());
        size_t size = sizeof(luma_header) + static_cast<size_t>(rand()) % (sizeof(words) - sizeof(luma_header));
        if (rand() % 2) size = sizeof(words);
        auto* h = reinterpret_cast<luma_header*>(words);
        do h->type = static_cast<uint16_t>(128 + rand() % 100); while (h->type == LUMA_QUIT || h->type == LUMA_CLOSE || h->type == LUMA_SCREEN || h->type == LUMA_ERROR);
        h->window = rand() % 4 ? p.window.h.window : static_cast<uint32_t>(rand());
        // Giant windows are legal but slow; the size stays small here.
        if (h->type == LUMA_CONFIGURE && size >= sizeof(luma_configure)) {
            auto* c = reinterpret_cast<luma_configure*>(words);
            c->rect.w %= 400;
            c->rect.h %= 400;
        }
        // The peer reads as well, or both sides would wait for each other.
        while (p.receive(0)) {}
        CHECK(::send(p.fd, words, size, MSG_NOSIGNAL) > 0);
        if (checkFailures > 3) break;
    }
    char tiny = 1;
    p.raw(&tiny, 1);
    p.quiet(300);
    p.configure(300, 200);
    CHECK(p.wait(LUMA_COMMIT));
    p.send(message<luma_header_only>(LUMA_QUIT));
    EQUAL(p.exitCode(), 0);
}
