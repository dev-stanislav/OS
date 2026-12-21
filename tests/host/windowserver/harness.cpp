#include "harness.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <minios.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <base/files.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <luma/session.h>

namespace wstest {

int failures = 0;
static const char* currentTest = "";
static bool verbose = false;

std::vector<TestCase>& registry()
{
    static std::vector<TestCase> tests;
    return tests;
}

void failAt(const char* file, int line, const char* text)
{
    failures++;
    const char* slash = strrchr(file, '/');
    fprintf(stderr, "FAIL %s (%s:%d): %s\n", currentTest, slash ? slash + 1 : file, line, text);
}

uint32_t rgb(uint32_t pixel) { return pixel & 0xffffff; }

int openFdCount()
{
    int n = 0;
    DIR* d = opendir("/proc/self/fd");
    if (!d) return -1;
    while (readdir(d)) n++;
    closedir(d);
    return n - 3;                       // ".", ".." and the directory itself
}

// --- Fixture --------------------------------------------------------------------
static int fixtureCounter = 0;

Fixture::Fixture(int w, int h)
{
    const char* base = getenv("WS_TEST_TMP");
    std::string root = base ? base : "/tmp";
    // Socket paths are limited to about 100 bytes: fall back to /tmp when the
    // build tree lies too deep.
    if (root.size() > 72) root = "/tmp";
    dir = base::format("%s/ws%d-%d", root.c_str(), (int)getpid(), fixtureCounter++);
    base::makeDirs(dir + "/root/Temporary/run");
    base::makeDirs(dir + "/home/Library/Preferences");
    setenv("MINIOS_ROOT", (dir + "/root").c_str(), 1);
    setenv("HOME", (dir + "/home").c_str(), 1);
    ws::Options o;
    o.headless = true;
    o.width = w;
    o.height = h;
    o.manualClock = true;
    o.socketPath = dir + "/s";
    o.tokensPath = dir + "/tokens";
    server = std::make_unique<ws::Server>(o);
    std::string error;
    if (!server->start(&error)) {
        fprintf(stderr, "cannot start the server: %s\n", error.c_str());
        exit(2);
    }
    pump();
}

Fixture::~Fixture()
{
    while (!clients.empty()) delete clients.back();
    server.reset();
    std::string cmd = "rm -rf '" + dir + "'";
    if (system(cmd.c_str()) != 0) fprintf(stderr, "cannot remove %s\n", dir.c_str());
}

void Fixture::pump()
{
    for (int round = 0; round < 200; round++) {
        server->iterate(0);
        bool got = false;
        for (TestClient* c : clients) got = c->drain() || got;
        if (!got && round >= 2) break;
    }
}

void Fixture::advance(int ms)
{
    for (int done = 0; done < ms; done += 4) {
        server->advanceClock(4 * ws::kMs);
        pump();
    }
}

void Fixture::settle(int ms)
{
    pump();
    for (int done = 0; done < ms && server->busy(); done += 4) {
        server->advanceClock(4 * ws::kMs);
        pump();
    }
    pump();
}

uint32_t Fixture::pixel(int x, int y)
{
    const ws::Surface& b = server->compositor->back();
    if (x < 0 || y < 0 || x >= b.width || y >= b.height) return 0xdead0000;
    return b.pixels[(size_t)y * b.stride + x] & 0xffffff;
}

void Fixture::click(int x, int y, uint32_t button)
{
    move(x, y);
    press(button);
    release(button);
}

void Fixture::chord(std::initializer_list<uint32_t> mods, uint32_t code)
{
    for (uint32_t m : mods) key(m, true);
    tap(code);
    std::vector<uint32_t> rev(mods);
    for (size_t i = rev.size(); i-- > 0;) key(rev[i], false);
}

bool Fixture::verify()
{
    return server->compositor->verify();
}

void Fixture::setPref(const char* domain, const char* key, const char* value)
{
    base::Prefs p(domain);
    p.set(key, value);
    // The watch descriptor works through a helper thread in the native
    // platform layer: load at once instead of waiting for it.
    server->prefAppearance->reload();
    server->prefInput->reload();
    server->prefDisplay->reload();
    server->prefDesktop->reload();
    server->loadSettings(false);
    pump();
}

// --- Client ----------------------------------------------------------------------
TestClient::TestClient(Fixture& fx, const char* appId, int token, bool hello) : f(fx)
{
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0) {
        perror("socketpair");
        exit(2);
    }
    fd = sv[1];
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    f.server->adoptClient(sv[0]);
    f.clients.push_back(this);
    if (!hello) return;
    luma_hello m{};
    m.version = LUMA_PROTOCOL_VERSION;
    if (token >= 0) memcpy(m.token, f.server->tokens[token], 16);
    snprintf(m.app_id, sizeof(m.app_id), "%s", appId);
    snprintf(m.app_name, sizeof(m.app_name), "%s app", appId);
    sendMsg(m, LUMA_HELLO);
    f.pump();
}

TestClient::~TestClient()
{
    for (Event& e : events)
        if (e.fd >= 0) close(e.fd);
    if (fd >= 0) close(fd);
    for (size_t i = 0; i < f.clients.size(); i++)
        if (f.clients[i] == this) f.clients.erase(f.clients.begin() + (long)i);
    if (f.server) f.pump();
}

bool TestClient::sendRaw(const void* data, size_t size, int passFd)
{
    struct iovec iov = {(void*)data, size};
    struct msghdr msg {};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {0};
    if (passFd >= 0) {
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        struct cmsghdr* cm = CMSG_FIRSTHDR(&msg);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(cm), &passFd, sizeof(int));
    }
    return sendmsg(fd, &msg, MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)size;
}

void TestClient::sendHeader(uint16_t type, uint32_t window)
{
    luma_header h{type, 0, window};
    sendRaw(&h, sizeof(h));
}

void TestClient::sendValue(uint16_t type, uint32_t window, uint32_t value)
{
    luma_value m{};
    m.value = value;
    sendMsg(m, type, window);
}

bool TestClient::drain()
{
    bool any = false;
    for (;;) {
        alignas(8) uint8_t buf[LUMA_MAX_MESSAGE];
        struct iovec iov = {buf, sizeof(buf)};
        alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int) * 4)];
        struct msghdr msg {};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        ssize_t n = recvmsg(fd, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n == 0 || (n < 0 && errno == ECONNRESET)) {
            if (!disconnected) any = true;
            disconnected = true;
            break;
        }
        if (n < 0) break;
        Event e;
        e.data.assign(buf, buf + n);
        for (struct cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm))
            if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) memcpy(&e.fd, CMSG_DATA(cm), sizeof(int));
        any = true;
        if ((size_t)n >= sizeof(luma_header)) handle(e);
        events.push_back(std::move(e));
    }
    return any;
}

void TestClient::handle(Event& e)
{
    switch (e.type()) {
    case LUMA_WELCOME:
    case LUMA_SCREEN:
        screen = e.as<luma_screen>();
        id = screen.client;
        rights = screen.rights;
        break;
    case LUMA_CONFIGURE: {
        const luma_configure& c = e.as<luma_configure>();
        WinState& w = wins[e.window()];
        bool resized = c.rect.w != w.rect.w || c.rect.h != w.rect.h;
        w.rect = ws::Rect(c.rect);
        w.state = c.state;
        w.serial = c.serial;
        w.workspace = c.workspace;
        if (autoCommit && w.buffer && resized) paint(e.window(), w.color);
        break;
    }
    case LUMA_CLOSE: wins[e.window()].closed = true; break;
    case LUMA_POPUP_DONE: wins[e.window()].popupDone = true; break;
    case LUMA_FRAME: wins[e.window()].frames++; break;
    case LUMA_PING: sendHeader(LUMA_PONG); break;
    case LUMA_ERROR: lastError = e.as<luma_error>(); break;
    default: break;
    }
}

bool TestClient::take(uint16_t type, Event* out, uint32_t window)
{
    for (size_t i = 0; i < events.size(); i++) {
        if (events[i].type() != type || (window && events[i].window() != window)) continue;
        if (out) *out = events[i];
        else if (events[i].fd >= 0) close(events[i].fd);
        events.erase(events.begin() + (long)i);
        return true;
    }
    return false;
}

int TestClient::count(uint16_t type, uint32_t window) const
{
    int n = 0;
    for (const Event& e : events)
        if (e.type() == type && (!window || e.window() == window)) n++;
    return n;
}

void TestClient::clearEvents()
{
    for (Event& e : events)
        if (e.fd >= 0) close(e.fd);
    events.clear();
}

uint32_t TestClient::create(const luma_window_create& in)
{
    luma_window_create m = in;
    uint32_t win = nextWindow++;
    sendMsg(m, LUMA_WINDOW_CREATE, win);
    f.pump();
    return win;
}

uint32_t TestClient::buffer(int w, int h, uint32_t color, bool opaque, int* fdOut)
{
    size_t bytes = (size_t)w * h * 4;
    int mem = minios_shm_create("wstest", bytes);
    uint32_t* p = (uint32_t*)mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, mem, 0);
    for (size_t i = 0; i < (size_t)w * h; i++) p[i] = color;
    munmap(p, bytes);
    luma_buffer_create m{};
    m.buffer = nextBuffer++;
    m.width = w;
    m.height = h;
    m.stride = w * 4;
    m.opaque = opaque;
    sendMsg(m, LUMA_BUFFER_CREATE, 0, mem);
    if (fdOut) *fdOut = mem;
    else close(mem);
    bufferSize_[m.buffer] = {w, h};
    return m.buffer;
}

void TestClient::commit(uint32_t win, uint32_t buf, uint32_t flags, const ws::Rect* damage)
{
    uint8_t raw[sizeof(luma_commit) + sizeof(luma_rect)] = {0};
    luma_commit* m = (luma_commit*)raw;
    m->h = luma_header{LUMA_COMMIT, 0, win};
    m->buffer = buf;
    m->serial = wins[win].serial;
    m->flags = flags;
    m->count = damage ? 1 : 0;
    if (damage) m->damage[0] = damage->luma();
    sendRaw(raw, sizeof(luma_commit) + (damage ? sizeof(luma_rect) : 0));
    WinState& w = wins[win];
    w.buffer = buf;
    w.bufW = bufferSize_[buf].first;
    w.bufH = bufferSize_[buf].second;
}

void TestClient::paint(uint32_t win, uint32_t color, bool opaque)
{
    WinState& w = wins[win];
    uint32_t old = w.buffer;
    uint32_t b = buffer(w.rect.w, w.rect.h, color, opaque);
    w.color = color;
    commit(win, b);
    if (old) {
        luma_buffer d{};
        d.buffer = old;
        sendMsg(d, LUMA_BUFFER_DESTROY);
    }
}

uint32_t TestClient::window(int w, int h, uint32_t color, uint32_t kind, uint32_t flags, uint32_t parent,
                            int radius, int x, int y)
{
    luma_window_create m{};
    m.kind = kind;
    m.flags = flags;
    m.parent = parent;
    m.rect = luma_rect{x, y, w, h};
    m.radius = radius;
    snprintf(m.title, sizeof(m.title), "window %u", nextWindow);
    uint32_t win = create(m);
    if (wins.count(win)) {
        paint(win, color);
        f.settle();
    }
    return win;
}

void TestClient::destroy(uint32_t win)
{
    sendHeader(LUMA_WINDOW_DESTROY, win);
    wins.erase(win);
    f.pump();
}

ws::Window* TestClient::server(uint32_t win) const
{
    for (auto& c : f.server->clients) {
        if (c->id != id) continue;
        auto it = c->windows.find(win);
        return it == c->windows.end() ? nullptr : it->second.get();
    }
    return nullptr;
}

uint32_t TestClient::gid(uint32_t win) const
{
    ws::Window* w = server(win);
    return w ? w->gid : 0;
}

}  // namespace wstest

int main(int argc, char** argv)
{
    const char* filter = "";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) wstest::verbose = true;
        else filter = argv[i];
    }
    // Scratch space inside the build tree unless told otherwise.
    if (!getenv("WS_TEST_TMP")) {
        base::makeDirs("build/host/windowserver/tmp");
        if (base::isDirectory("build/host/windowserver/tmp")) {
            char real[4096];
            if (realpath("build/host/windowserver/tmp", real)) setenv("WS_TEST_TMP", real, 1);
        }
    }
    ws::quiet = !wstest::verbose;
    int ran = 0;
    for (const wstest::TestCase& t : wstest::registry()) {
        if (strncmp(t.name, filter, strlen(filter)) != 0) continue;
        wstest::currentTest = t.name;
        int before = wstest::failures;
        if (wstest::verbose) fprintf(stderr, "  %s\n", t.name);
        t.fn();
        ran++;
        if (wstest::failures != before && !wstest::verbose) fprintf(stderr, "  in %s\n", t.name);
    }
    printf("windowserver: %d tests, %d failures\n", ran, wstest::failures);
    return wstest::failures ? 1 : 0;
}
