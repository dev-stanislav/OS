// Connection, windows, buffers, focus and stacking.
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <base/files.h>
#include <base/strings.h>

#include "harness.h"

using namespace wstest;
using ws::Rect;

TEST(hello_welcome_and_rights)
{
    Fixture f;
    TestClient app(f, "editor");
    Event e;
    REQUIRE(app.take(LUMA_WELCOME, &e));
    const luma_screen& s = e.as<luma_screen>();
    CHECK_EQ(s.version, LUMA_PROTOCOL_VERSION);
    CHECK_EQ(s.width, 640);
    CHECK_EQ(s.height, 480);
    CHECK_EQ(s.rights, 0);
    CHECK(s.client != 0);
    CHECK_EQ(s.work.w, 640);
    CHECK(s.scale == 1.0f);

    // The tokens file grants what it says, and only the right token does.
    std::string text;
    CHECK(base::readFile(f.dir + "/tokens", &text));
    std::vector<std::string> lines = base::split(base::trim(text), '\n');
    REQUIRE(lines.size() == 3);
    CHECK(base::startsWith(lines[0], "3 ") && lines[0].size() == 34);
    CHECK(base::startsWith(lines[1], "5 "));
    CHECK(base::startsWith(lines[2], "4 "));
    struct stat st;
    CHECK(stat((f.dir + "/tokens").c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    TestClient login(f, "loginwindow", 0), shell(f, "luma", 1), shot(f, "screenshot", 2);
    CHECK_EQ(login.rights, LUMA_RIGHT_SHELL | LUMA_RIGHT_LOCK);
    CHECK_EQ(shell.rights, LUMA_RIGHT_SHELL | LUMA_RIGHT_CAPTURE);
    CHECK_EQ(shot.rights, LUMA_RIGHT_CAPTURE);

    // An unknown token is an ordinary application.
    TestClient stranger(f, "x", -1, false);
    luma_hello h{};
    h.version = LUMA_PROTOCOL_VERSION;
    memset(h.token, 0x5a, 16);
    stranger.sendMsg(h, LUMA_HELLO);
    f.pump();
    CHECK_EQ(stranger.rights, 0);
    CHECK(!stranger.disconnected);
}

TEST(connect_through_the_socket)
{
    Fixture f;
    int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    struct sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/s", f.dir.c_str());
    REQUIRE(connect(fd, (struct sockaddr*)&addr, sizeof(addr)) == 0);
    luma_hello h{};
    h.h.type = LUMA_HELLO;
    h.version = LUMA_PROTOCOL_VERSION;
    strcpy(h.app_id, "direct");
    CHECK(send(fd, &h, sizeof(h), 0) == (ssize_t)sizeof(h));
    f.pump();
    luma_screen s{};
    CHECK(recv(fd, &s, sizeof(s), MSG_DONTWAIT) == (ssize_t)sizeof(s));
    CHECK_EQ(s.h.type, LUMA_WELCOME);
    CHECK_EQ(f.server->clients.size(), 1);
    close(fd);
    f.pump();
    CHECK_EQ(f.server->clients.size(), 0);
}

TEST(window_appears_with_its_pixels)
{
    Fixture f;
    TestClient app(f, "editor");
    uint32_t w = app.window(200, 120, 0xff3366cc);
    REQUIRE(app.wins.count(w));
    Rect r = app.wins[w].rect;
    CHECK_EQ(r.w, 200);
    CHECK_EQ(r.h, 120);
    // The first window is centred in the work area.
    CHECK_EQ(r.x, (640 - 200) / 2);
    CHECK_EQ(r.y, (480 - 120) / 2);
    CHECK_EQ(f.pixel(r.x + 100, r.y + 60), 0x3366cc);
    CHECK_EQ(f.pixel(5, 5), ws::design::kBackdrop & 0xffffff);
    CHECK(app.wins[w].state & LUMA_STATE_FOCUSED);
    CHECK(app.wins[w].state & LUMA_STATE_VISIBLE);
    CHECK(f.server->focus == app.server(w));
    CHECK(f.verify());

    // Destroying it brings the background back and releases the buffer.
    app.clearEvents();
    app.destroy(w);
    f.settle();
    CHECK_EQ(f.pixel(r.x + 100, r.y + 60), ws::design::kBackdrop & 0xffffff);
    CHECK(app.take(LUMA_BUFFER_RELEASE));
    CHECK(f.server->focus == nullptr);
    CHECK(f.verify());
}

TEST(rounded_corners_and_shadow)
{
    Fixture f;
    TestClient app(f, "editor");
    uint32_t w = app.window(240, 160, 0xffffffff, LUMA_KIND_NORMAL, LUMA_WF_RESIZABLE, 0, 12);
    Rect r = app.wins[w].rect;
    uint32_t bg = ws::design::kBackdrop & 0xffffff;
    // The very corner pixel is outside the rounded shape: no white there.
    uint32_t corner = f.pixel(r.x, r.y);
    CHECK(corner != 0xffffff);
    CHECK_EQ(f.pixel(r.x + 12, r.y + 12), 0xffffff);
    CHECK_EQ(f.pixel(r.x + 120, r.y), 0xffffff);
    // Antialiasing: somewhere along the corner there is a mixed pixel.
    bool mixed = false;
    for (int i = 0; i < 12; i++) {
        uint32_t p = f.pixel(r.x + i, r.y + 3);
        if (p != 0xffffff && (p & 0xff) > (bg & 0xff) + 20) mixed = true;
    }
    CHECK(mixed);
    // Below the window the shadow darkens the background, far away it does not.
    uint32_t under = f.pixel(r.x + 120, r.bottom() + 6);
    CHECK((under & 0xff) < (bg & 0xff));
    CHECK_EQ(f.pixel(r.x + 120, r.bottom() + 110), bg);
    // The one-pixel outline hugs the edge.
    uint32_t side = f.pixel(r.x - 1, r.y + 80);
    CHECK((side & 0xff) < (f.pixel(r.x - 30, r.y + 80) & 0xff) + 1);
    CHECK(f.verify());

    // Without the shadow flag there is none.
    TestClient other(f, "plain");
    uint32_t p = other.window(100, 60, 0xff00ff00, LUMA_KIND_NORMAL, LUMA_WF_NO_SHADOW, 0, 0, 10, 10);
    Rect pr = other.wins[p].rect;
    CHECK_EQ(f.pixel(pr.x + 50, pr.bottom() + 4), bg);
    CHECK(f.verify());
}

TEST(click_raises_and_focuses)
{
    Fixture f;
    TestClient a(f, "a"), b(f, "b");
    uint32_t wa = a.window(200, 200, 0xffff0000, LUMA_KIND_NORMAL, 0, 0, 0, 50, 50);
    uint32_t wb = b.window(200, 200, 0xff0000ff, LUMA_KIND_NORMAL, 0, 0, 0, 150, 100);
    CHECK(f.server->focus == b.server(wb));
    CHECK_EQ(f.pixel(200, 200), 0x0000ff);      // b is on top where they overlap
    CHECK(!(a.wins[wa].state & LUMA_STATE_FOCUSED));

    a.clearEvents();
    b.clearEvents();
    f.click(70, 70);                            // a part of `a` that sticks out
    f.settle();
    CHECK(f.server->focus == a.server(wa));
    CHECK_EQ(f.pixel(200, 200), 0xff0000);
    CHECK(a.wins[wa].state & LUMA_STATE_FOCUSED);
    CHECK(!(b.wins[wb].state & LUMA_STATE_FOCUSED));
    // The click itself was delivered, with window coordinates.
    Event e;
    bool down = false;
    while (a.take(LUMA_POINTER, &e)) {
        const luma_pointer& p = e.as<luma_pointer>();
        if (p.kind == LUMA_POINTER_DOWN) {
            down = true;
            CHECK_EQ(p.x, 20);
            CHECK_EQ(p.y, 20);
            CHECK_EQ(p.screen_x, 70);
            CHECK_EQ(p.button, 1);
            CHECK_EQ(p.clicks, 1);
            CHECK(p.serial != 0);
        }
    }
    CHECK(down);
    while (b.take(LUMA_POINTER, &e)) CHECK_EQ(e.as<luma_pointer>().kind, LUMA_POINTER_LEAVE);
    CHECK(f.verify());

    // When the key window goes away, the one below takes over.
    a.destroy(wa);
    f.settle();
    CHECK(f.server->focus == b.server(wb));
    CHECK(b.wins[wb].state & LUMA_STATE_FOCUSED);
}

TEST(keys_go_to_the_focused_window)
{
    Fixture f;
    TestClient a(f, "a"), b(f, "b");
    uint32_t wa = a.window(100, 100, 0xffff0000, LUMA_KIND_NORMAL, 0, 0, 0, 10, 10);
    uint32_t wb = b.window(100, 100, 0xff0000ff, LUMA_KIND_NORMAL, 0, 0, 0, 200, 10);
    (void)wa;
    a.clearEvents();
    b.clearEvents();
    f.tap(KEY_H);
    f.key(KEY_LEFTSHIFT, true);
    f.tap(KEY_I);
    f.key(KEY_LEFTSHIFT, false);
    CHECK_EQ(a.count(LUMA_KEY), 0);
    Event e;
    REQUIRE(b.take(LUMA_KEY, &e, wb));
    const luma_key& k = e.as<luma_key>();
    CHECK_EQ(k.down, 1);
    CHECK_EQ(k.code, KEY_H);
    CHECK_EQ(k.sym, 'h');
    CHECK_EQ(k.base, 'h');
    CHECK(!strcmp(k.text, "h"));
    REQUIRE(b.take(LUMA_KEY, &e));
    CHECK_EQ(e.as<luma_key>().down, 0);
    CHECK(!strcmp(e.as<luma_key>().text, ""));
    REQUIRE(b.take(LUMA_KEY, &e));              // shift down
    CHECK_EQ(e.as<luma_key>().sym, LUMA_SYM_KEY | KEY_LEFTSHIFT);
    REQUIRE(b.take(LUMA_KEY, &e));
    CHECK_EQ(e.as<luma_key>().sym, 'I');
    CHECK_EQ(e.as<luma_key>().base, 'i');
    CHECK_EQ(e.as<luma_key>().mods, LUMA_MOD_SHIFT);
    CHECK(!strcmp(e.as<luma_key>().text, "I"));
}
