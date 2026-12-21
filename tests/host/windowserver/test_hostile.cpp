// Clients that are broken or malicious must not hurt the server or each other.
#include <errno.h>
#include <fcntl.h>
#include <minios.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

#include "harness.h"

using namespace wstest;
using ws::Rect;

namespace {
struct Rng {
    uint32_t s;
    uint32_t next() { return s = s * 1664525u + 1013904223u, s >> 8; }
};

bool gotError(TestClient& c, uint32_t code)
{
    Event e;
    if (!c.take(LUMA_ERROR, &e)) return false;
    return e.as<luma_error>().code == code && c.disconnected;
}
}  // namespace

TEST(malformed_messages_give_an_error_and_a_disconnect)
{
    Fixture f;
    {   // Anything before LUMA_HELLO.
        TestClient c(f, "x", -1, false);
        c.sendHeader(LUMA_PONG);
        f.pump();
        CHECK(gotError(c, EPROTO));
    }
    {   // Wrong protocol version.
        TestClient c(f, "x", -1, false);
        luma_hello h{};
        h.version = 99;
        c.sendMsg(h, LUMA_HELLO);
        f.pump();
        CHECK(gotError(c, EPROTO));
    }
    {   // Shorter than a header.
        TestClient c(f, "x");
        uint8_t two[2] = {1, 0};
        c.sendRaw(two, 2);
        f.pump();
        CHECK(gotError(c, EINVAL));
    }
    {   // Unknown request.
        TestClient c(f, "x");
        c.sendHeader(63);
        f.pump();
        CHECK(gotError(c, ENOSYS));
    }
    {   // Truncated fixed part.
        TestClient c(f, "x");
        luma_window_create m{};
        m.h = luma_header{LUMA_WINDOW_CREATE, 0, 1};
        c.sendRaw(&m, sizeof(m) - 4);
        f.pump();
        CHECK(gotError(c, EINVAL));
    }
    {   // Count that does not match the size.
        TestClient c(f, "x");
        uint32_t w = c.window(50, 50);
        uint8_t raw[sizeof(luma_commit) + 2 * sizeof(luma_rect)] = {0};
        luma_commit* m = (luma_commit*)raw;
        m->h = luma_header{LUMA_COMMIT, 0, w};
        m->buffer = c.wins[w].buffer;
        m->count = 5;
        c.sendRaw(raw, sizeof(raw));
        f.pump();
        CHECK(gotError(c, EINVAL));
    }
    {   // More rectangles than allowed.
        TestClient c(f, "x");
        uint32_t w = c.window(50, 50);
        std::vector<uint8_t> raw(sizeof(luma_window_input) + 40 * sizeof(luma_rect));
        luma_window_input* m = (luma_window_input*)raw.data();
        m->h = luma_header{LUMA_WINDOW_INPUT, 0, w};
        m->count = 40;
        c.sendRaw(raw.data(), raw.size());
        f.pump();
        CHECK(gotError(c, EINVAL));
    }
    {   // A window that does not exist.
        TestClient c(f, "x");
        c.sendHeader(LUMA_WINDOW_DESTROY, 77);
        f.pump();
        CHECK(gotError(c, ENOENT));
    }
    {   // Shell requests without the right.
        TestClient c(f, "x");
        c.sendHeader(LUMA_SHELL_SUBSCRIBE);
        f.pump();
        CHECK(gotError(c, EPERM));
    }
    {   // Shell window kinds without the right.
        TestClient c(f, "x");
        luma_window_create m{};
        m.kind = LUMA_KIND_LOCK;
        m.rect = luma_rect{0, 0, 10, 10};
        c.sendMsg(m, LUMA_WINDOW_CREATE, 1);
        f.pump();
        CHECK(gotError(c, EPERM));
    }
    {   // The lock right is separate from the shell right.
        TestClient c(f, "luma", 1);
        c.sendValue(LUMA_SHELL_LOCK, 0, 1);
        f.pump();
        CHECK(gotError(c, EPERM));
        CHECK(!f.server->locked);
    }
    {   // Reserved header field.
        TestClient c(f, "x");
        luma_header h{LUMA_PONG, 7, 0};
        c.sendRaw(&h, sizeof(h));
        f.pump();
        CHECK(gotError(c, EINVAL));
    }
    {   // Buffer without a descriptor, and with a lying size.
        TestClient c(f, "x");
        luma_buffer_create m{};
        m.buffer = 1;
        m.width = m.height = 10;
        m.stride = 40;
        c.sendMsg(m, LUMA_BUFFER_CREATE);
        f.pump();
        CHECK(gotError(c, EBADF));
    }
    {
        TestClient c(f, "x");
        int fd = minios_shm_create("small", 100);
        luma_buffer_create m{};
        m.buffer = 1;
        m.width = 1000;
        m.height = 1000;
        m.stride = 4000;
        c.sendMsg(m, LUMA_BUFFER_CREATE, 0, fd);
        close(fd);
        f.pump();
        CHECK(gotError(c, EINVAL));
    }
    {   // Bad geometry of a buffer: overflowing products, small strides.
        TestClient c(f, "x");
        int fd = minios_shm_create("b", 4096);
        luma_buffer_create m{};
        m.buffer = 1;
        m.width = 0x7fffffff;
        m.height = 0x7fffffff;
        m.stride = 4;
        c.sendMsg(m, LUMA_BUFFER_CREATE, 0, fd);
        close(fd);
        f.pump();
        CHECK(gotError(c, EINVAL));
    }
    {   // Commit of somebody else's or a missing buffer.
        TestClient c(f, "x");
        uint32_t w = c.window(50, 50);
        luma_commit m{};
        m.buffer = 999;
        c.sendMsg(m, LUMA_COMMIT, w);
        f.pump();
        CHECK(gotError(c, ENOENT));
    }
    {   // Serial from the future.
        TestClient c(f, "x");
        uint32_t w = c.window(50, 50);
        luma_commit m{};
        m.buffer = c.wins[w].buffer;
        m.serial = 1000;
        c.sendMsg(m, LUMA_COMMIT, w);
        f.pump();
        CHECK(gotError(c, EINVAL));
    }
    {   // Two descriptors in one message.
        TestClient c(f, "x");
        int a = minios_shm_create("a", 4096), b = minios_shm_create("b", 4096);
        luma_buffer_create m{};
        m.h.type = LUMA_BUFFER_CREATE;
        m.buffer = 1;
        m.width = m.height = 10;
        m.stride = 40;
        struct iovec iov = {&m, sizeof(m)};
        struct msghdr msg {};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        alignas(struct cmsghdr) char control[CMSG_SPACE(2 * sizeof(int))] = {0};
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        struct cmsghdr* cm = CMSG_FIRSTHDR(&msg);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(2 * sizeof(int));
        int both[2] = {a, b};
        memcpy(CMSG_DATA(cm), both, sizeof(both));
        CHECK(sendmsg(c.fd, &msg, 0) > 0);
        close(a);
        close(b);
        f.pump();
        CHECK(gotError(c, EMSGSIZE));
    }
    // The server is still fine and serves a well-behaved client.
    TestClient good(f, "good");
    uint32_t w = good.window(100, 100, 0xff123456, LUMA_KIND_NORMAL, 0, 0, 0, 10, 10);
    CHECK_EQ(f.pixel(50, 50), 0x123456);
    CHECK(good.wins.count(w) == 1);
    CHECK_EQ(f.server->clients.size(), 1);
}

TEST(fuzzed_packets_never_crash_the_server)
{
    Fixture f;
    TestClient good(f, "good");
    uint32_t gw = good.window(120, 90, 0xff00ff00, LUMA_KIND_NORMAL, 0, 0, 0, 20, 20);
    int fdsBefore = openFdCount();
    Rng rng{12345};
    // Structure-aware: the right size for the type, so that the handlers and
    // not only the size checks see the nonsense.
    struct Shape { uint16_t type, fixed, tail; };       // tail: bytes per counted item
    static const Shape shapes[] = {
        {LUMA_WINDOW_CREATE, sizeof(luma_window_create), 0}, {LUMA_WINDOW_DESTROY, 8, 0},
        {LUMA_WINDOW_TITLE, sizeof(luma_window_title), 0}, {LUMA_WINDOW_LIMITS, sizeof(luma_window_limits), 0},
        {LUMA_WINDOW_STATE, sizeof(luma_window_state), 0}, {LUMA_WINDOW_GEOMETRY, sizeof(luma_window_geometry), 0},
        {LUMA_WINDOW_DRAG, sizeof(luma_window_drag), 0},
        {LUMA_WINDOW_MATERIALS, sizeof(luma_window_materials), sizeof(luma_material)},
        {LUMA_WINDOW_INPUT, sizeof(luma_window_input), sizeof(luma_rect)},
        {LUMA_BUFFER_CREATE, sizeof(luma_buffer_create), 0}, {LUMA_BUFFER_DESTROY, sizeof(luma_buffer), 0},
        {LUMA_COMMIT, sizeof(luma_commit), sizeof(luma_rect)}, {LUMA_SET_CURSOR, sizeof(luma_value), 0},
        {LUMA_SET_MENU, sizeof(luma_text), 1}, {LUMA_CLIPBOARD_SET, sizeof(luma_data), 0},
        {LUMA_CLIPBOARD_GET, sizeof(luma_clipboard_get), 0}, {LUMA_DRAG_START, sizeof(luma_data), 0},
        {LUMA_DRAG_STATUS, sizeof(luma_value), 0}, {LUMA_DRAG_FINISH, sizeof(luma_value), 0},
        {LUMA_APP_OPEN, sizeof(luma_app_open), 1}, {LUMA_APP_BADGE, sizeof(luma_text), 1},
        {LUMA_IDLE_INHIBIT, sizeof(luma_value), 0}, {LUMA_PONG, 8, 0}, {LUMA_SHELL_SUBSCRIBE, 8, 0},
        {LUMA_SHELL_WINDOW, sizeof(luma_shell_window), 0}, {LUMA_SHELL_APP, sizeof(luma_shell_app), 0},
        {LUMA_SHELL_MENU_ACTION, sizeof(luma_shell_menu_action), 0},
        {LUMA_SHELL_RESERVE, sizeof(luma_shell_reserve), 0}, {LUMA_SHELL_HOTKEY, sizeof(luma_shell_hotkey), 0},
        {LUMA_SHELL_ICON_RECT, sizeof(luma_shell_icon_rect), 0}, {LUMA_SHELL_WORKSPACE, sizeof(luma_workspace), 0},
        {LUMA_SHELL_OVERVIEW, sizeof(luma_value), 0}, {LUMA_SHELL_LAYOUT, sizeof(luma_layout), 0},
        {LUMA_SHELL_LOCK, sizeof(luma_value), 0}, {LUMA_SHELL_CAPTURE, sizeof(luma_shell_capture), 0},
    };
    int accepted = 0;
    for (int round = 0; round < 400; round++) {
        // First ordinary applications, which must not be able to disturb anyone;
        // then every kind of rights, which the server must merely survive.
        bool trusted = round >= 250;
        if (round == 250) {
            f.settle();
            CHECK_EQ(f.server->clients.size(), 1);
            CHECK(!good.disconnected);
            CHECK(f.server->focus == nullptr || f.server->focus->client->appId == "good");
            CHECK(f.server->hotkeys.empty() && f.server->reserves.empty() && !f.server->locked);
        }
        TestClient c(f, "fuzz", trusted ? round % 3 : -1);
        uint32_t w = c.window(40 + round % 100, 40, 0xff111111);
        for (int i = 0; i < 12 && !c.disconnected; i++) {
            alignas(8) uint8_t buf[2048];
            // Ordinary clients mostly stay away from what they may not do anyway.
            size_t pick = rng.next() % (sizeof(shapes) / sizeof(shapes[0]));
            if (!trusted && shapes[pick].type >= LUMA_SHELL_SUBSCRIBE && rng.next() % 8) pick = rng.next() % 23;
            const Shape& sh = shapes[pick];
            uint32_t count = sh.tail ? rng.next() % 6 : 0;
            size_t size = sh.fixed + (size_t)count * sh.tail;
            // Words that are zero, small, plausible, or wild.
            for (size_t k = 0; k + 4 <= sizeof(buf); k += 4) {
                uint32_t v = 0, pick = rng.next() % 40;
                if (pick >= 26 && pick < 36) v = rng.next() % 9;
                else if (pick == 36 || pick == 37) v = rng.next() % 700;
                else if (pick == 38) v = rng.next() << 8 | rng.next();
                else if (pick == 39) v = (uint32_t)-(int)(rng.next() % 300);
                memcpy(buf + k, &v, 4);
            }
            luma_header* h = (luma_header*)buf;
            h->type = sh.type;
            h->reserved = 0;
            h->window = rng.next() % 8 ? w : rng.next() % 5;
            // Plausible values where pure chance would never get through.
            uint32_t* word = (uint32_t*)buf;
            bool sane = rng.next() % 4 != 0;
            if (sane && (sh.type == LUMA_BUFFER_DESTROY || sh.type == LUMA_COMMIT)) word[2] = c.wins[w].buffer;
            if (sane && sh.type == LUMA_COMMIT) word[3] = c.wins[w].serial, word[4] = rng.next() % 2;
            if (sane && sh.type == LUMA_WINDOW_CREATE) {
                word[2] = rng.next() % 5, word[3] &= 0x7ff, word[4] = rng.next() % 2 ? w : 0;
                word[7] = 1 + rng.next() % 300, word[8] = 1 + rng.next() % 200;     // rect.w, rect.h
            }
            if (sane && sh.type == LUMA_BUFFER_CREATE) {
                word[2] = 50 + (uint32_t)i, word[3] = 1 + rng.next() % 64, word[4] = 1 + rng.next() % 64;
                word[5] = word[3] * 4;
            }
            if (sane && sh.type == LUMA_DRAG_START) word[4] = 1 + rng.next() % 7, word[6] = 0;
            if (sane && (sh.type == LUMA_WINDOW_STATE)) word[2] &= 0x4f, word[3] &= 0x4f & ~word[2];
            if (sane && sh.type == LUMA_WINDOW_GEOMETRY) word[4] = 1 + rng.next() % 400, word[5] = 1 + rng.next() % 300;
            if (sh.tail) memcpy(buf + sh.fixed - 4 - (sh.type == LUMA_COMMIT ? 0 : 0), &count, 4);
            if (sh.type == LUMA_WINDOW_CREATE) h->window = 100 + (uint32_t)i;
            if (rng.next() % 16 == 0) size += rng.next() % 9;          // sometimes the size is off
            if (rng.next() % 16 == 0) size -= rng.next() % 9;
            int pass = -1;
            if (sh.type == LUMA_BUFFER_CREATE || sh.type == LUMA_CLIPBOARD_SET || sh.type == LUMA_DRAG_START ||
                rng.next() % 9 == 0)
                pass = minios_shm_create("fuzz", 1 + rng.next() % 300000);
            c.sendRaw(buf, size, pass);
            if (pass >= 0) close(pass);
            f.pump();
            if (!c.disconnected) accepted++;
            else if (getenv("WS_TEST_VERBOSE")) fprintf(stderr, "fuzz-reject %u %s\n", sh.type, c.lastError.text);
        }
        if (round % 8 == 0) {
            f.server->inputPosition(rng.next() % 640, rng.next() % 480);
            f.server->inputButton(1, rng.next() % 2);
            f.server->inputKey(KEY_A + rng.next() % 20, rng.next() % 2);
        }
        f.advance((int)(rng.next() % 40));
        if (f.server->locked) f.server->setLocked(false, nullptr);
    }
    if (getenv("WS_TEST_VERBOSE")) fprintf(stderr, "fuzz: %d messages accepted\n", accepted);
    CHECK(accepted > 500);                      // the fuzzer got past the front door
    f.server->inputButton(1, false);
    for (uint32_t k = KEY_A; k < KEY_A + 20; k++) f.server->inputKey(k, false);
    f.settle();
    // Nothing leaked; a new client is served as if nothing had happened.  (The
    // first one may have been closed by a fuzzer with shell rights.)
    (void)gw;
    if (f.server->overviewMode != LUMA_OVERVIEW_OFF) f.server->setOverview(LUMA_OVERVIEW_OFF);
    f.server->setWorkspace(0, false);
    {
        TestClient again(f, "again");
        uint32_t aw = again.window(100, 80, 0xff00ffee, LUMA_KIND_NORMAL, 0, 0, 0, 30, 30);
        f.settle();
        CHECK(f.server->focus == again.server(aw));
        CHECK_EQ(f.pixel(60, 60), 0x00ffee);
        CHECK(f.verify());
        again.destroy(aw);
    }
    if (!good.disconnected) good.destroy(gw);
    good.clearEvents();
    f.settle();
    CHECK(openFdCount() <= fdsBefore);
    CHECK(f.server->hotkeys.empty());
    CHECK(f.server->reserves.empty());
    CHECK(f.server->stack.empty());
}

TEST(truncated_shared_memory_does_not_kill_the_server)
{
    Fixture f;
    TestClient bad(f, "bad"), good(f, "good");
    uint32_t gw = good.window(100, 100, 0xff00ff00, LUMA_KIND_NORMAL, 0, 0, 0, 300, 300);
    luma_window_create m{};
    m.kind = LUMA_KIND_NORMAL;
    m.rect = luma_rect{10, 10, 200, 200};
    uint32_t w = bad.create(m);
    int fd = -1;
    uint32_t b = bad.buffer(200, 200, 0xffff0000, true, &fd);
    bad.commit(w, b);
    f.settle();
    CHECK_EQ(f.pixel(100, 100), 0xff0000);
    // Take the pixels away while the window is on screen, then force a redraw.
    CHECK(ftruncate(fd, 0) == 0);
    bad.commit(w, b);
    f.settle();
    CHECK(bad.disconnected);
    Event e;
    REQUIRE(bad.take(LUMA_ERROR, &e));
    CHECK_EQ(e.as<luma_error>().code, EFAULT);
    CHECK(!good.disconnected);
    CHECK_EQ(f.pixel(350, 350), 0x00ff00);
    CHECK(f.pixel(100, 100) != 0xff0000);       // its window went with it
    CHECK_EQ(f.server->clients.size(), 1);
    CHECK(f.verify());
    close(fd);
    (void)gw;
}

TEST(client_that_does_not_read_is_disconnected)
{
    Fixture f;
    TestClient deaf(f, "deaf"), good(f, "good");
    uint32_t w = deaf.window(200, 200, 0xff222222, LUMA_KIND_NORMAL, 0, 0, 0, 100, 100);
    (void)w;
    // Never reads again: the pointer runs over its window for a long time.
    for (size_t i = 0; i < f.clients.size(); i++)
        if (f.clients[i] == &deaf) f.clients.erase(f.clients.begin() + (long)i);
    for (int i = 0; i < 20000 && f.server->clients.size() == 2; i++) {
        f.server->inputPosition(120 + i % 150, 120 + (i / 7) % 150);
        if (i % 64 == 0) f.server->iterate(0);
    }
    f.pump();
    CHECK_EQ(f.server->clients.size(), 1);
    // The queue was bounded.
    CHECK(!good.disconnected);
    f.clients.push_back(&deaf);
    good.window(50, 50, 0xff00ffff, LUMA_KIND_NORMAL, 0, 0, 0, 5, 5);
    CHECK_EQ(f.pixel(20, 20), 0x00ffff);
}

TEST(flooding_client_does_not_starve_the_others)
{
    Fixture f;
    TestClient flood(f, "flood"), good(f, "good");
    uint32_t fw = flood.window(100, 100, 0xff333333, LUMA_KIND_NORMAL, 0, 0, 0, 10, 10);
    luma_window_create m{};
    m.kind = LUMA_KIND_NORMAL;
    m.rect = luma_rect{300, 300, 80, 80};
    uint32_t gw = good.create(m);
    good.paint(gw, 0xffabcdef);
    // Thousands of requests are queued before the server gets to run once ...
    luma_window_title t{};
    strcpy(t.title, "spam");
    int sent = 0;
    for (int i = 0; i < 5000; i++)
        if (flood.sendMsg(t, LUMA_WINDOW_TITLE, fw)) sent++;
    CHECK(sent > 100);
    // ... and one round of the loop serves both: the flood only gets its share.
    f.server->iterate(0);
    CHECK(good.server(gw) && good.server(gw)->mapped);
    CHECK(!f.server->clients[0]->dead);
    f.server->advanceClock(400 * ws::kMs);      // time only: the open animation
    CHECK_EQ(f.pixel(340, 340), 0xabcdef);
    f.pump();
    CHECK(!flood.disconnected);                 // talking a lot is allowed
}

TEST(limits_per_client)
{
    Fixture f;
    TestClient c(f, "greedy");
    luma_window_create m{};
    m.kind = LUMA_KIND_NORMAL;
    m.rect = luma_rect{0, 0, 10, 10};
    for (size_t i = 0; i < ws::kMaxWindows + 1 && !c.disconnected; i++) {
        c.sendMsg(m, LUMA_WINDOW_CREATE, (uint32_t)i + 1);
        if (i % 32 == 0) f.pump();
    }
    f.pump();
    CHECK(c.disconnected);
    CHECK_EQ(c.lastError.code, ENOSPC);
    CHECK(f.server->stack.empty());

    TestClient d(f, "memory");
    // 16384 x 16384 would be a gigabyte: refused by the per-client budget.
    int fd = minios_shm_create("huge", 4096);
    luma_buffer_create b{};
    b.buffer = 1;
    b.width = 16384;
    b.height = 16384;
    b.stride = 16384 * 4;
    d.sendMsg(b, LUMA_BUFFER_CREATE, 0, fd);
    close(fd);
    f.pump();
    CHECK(d.disconnected);
    CHECK_EQ(d.lastError.code, ENOMEM);
}
