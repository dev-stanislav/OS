// The shell interface: information, actions, menus, capture, lock, overview.
#include <sys/mman.h>
#include <unistd.h>

#include "harness.h"

using namespace wstest;
using ws::Rect;

static const uint32_t kAll = LUMA_WF_RESIZABLE | LUMA_WF_MINIMIZABLE | LUMA_WF_CLOSABLE | LUMA_WF_ZOOMABLE;

TEST(shell_sees_windows_and_applications)
{
    Fixture f;
    TestClient early(f, "early");
    uint32_t ew = early.window(100, 100, 0xff111111, LUMA_KIND_NORMAL, kAll, 0, 0, 10, 10);
    TestClient shell(f, "luma", 1);
    shell.sendHeader(LUMA_SHELL_SUBSCRIBE);
    f.pump();
    // The state at the time of subscription.
    Event e;
    REQUIRE(shell.take(LUMA_INFO_WORKSPACE, &e));
    REQUIRE(shell.take(LUMA_INFO_APP, &e));
    CHECK(!strcmp(e.as<luma_info_app>().app_id, "early"));
    CHECK(!strcmp(e.as<luma_info_app>().app_name, "early app"));
    CHECK_EQ(e.window(), early.id);
    CHECK_EQ(e.as<luma_info_app>().active, 1);
    CHECK_EQ(e.as<luma_info_app>().pid, getpid());
    REQUIRE(shell.take(LUMA_INFO_WINDOW, &e));
    CHECK_EQ(e.window(), early.gid(ew));
    CHECK_EQ(e.as<luma_info_window>().client, early.id);
    CHECK(!strcmp(e.as<luma_info_window>().title, "window 1"));
    CHECK_EQ(e.as<luma_info_window>().order, 0);
    CHECK(e.as<luma_info_window>().state & LUMA_STATE_FOCUSED);
    CHECK(Rect(e.as<luma_info_window>().rect) == Rect(10, 10, 100, 100));
    shell.clearEvents();

    // A new application and window; the order of the old one changes.
    TestClient app(f, "editor");
    uint32_t w = app.window(120, 90, 0xff222222, LUMA_KIND_NORMAL, kAll, 0, 0, 200, 200);
    bool appSeen = false;
    uint32_t orderNew = 99, orderOld = 99;
    while (shell.take(LUMA_INFO_APP, &e)) appSeen = appSeen || !strcmp(e.as<luma_info_app>().app_id, "editor");
    while (shell.take(LUMA_INFO_WINDOW, &e)) {
        if (e.window() == app.gid(w)) orderNew = e.as<luma_info_window>().order;
        if (e.window() == early.gid(ew)) orderOld = e.as<luma_info_window>().order;
    }
    CHECK(appSeen);
    CHECK_EQ(orderNew, 0);
    CHECK_EQ(orderOld, 1);
    // Title, badge, menu.
    luma_window_title t{};
    strcpy(t.title, "Notes.txt");
    app.sendMsg(t, LUMA_WINDOW_TITLE, w);
    f.pump();
    REQUIRE(shell.take(LUMA_INFO_WINDOW, &e));
    CHECK(!strcmp(e.as<luma_info_window>().title, "Notes.txt"));
    char raw[sizeof(luma_text) + 64] = {0};
    luma_text* text = (luma_text*)raw;
    text->h.type = LUMA_APP_BADGE;
    text->length = 13;
    memcpy(text->text, "progress:0.42", 13);
    app.sendRaw(raw, sizeof(luma_text) + 13);
    f.pump();
    REQUIRE(shell.take(LUMA_INFO_APP, &e));
    CHECK(!strcmp(e.as<luma_info_app>().badge, "progress:0.42"));
    const char* menu = "0\t0\t\t\t\tFile\n1\t10\t\tCtrl+S\t\tSave\n1\t11\td\t\t\tRevert";
    text->h.type = LUMA_SET_MENU;
    text->length = (uint32_t)strlen(menu);
    std::vector<uint8_t> big(sizeof(luma_text) + strlen(menu));
    memcpy(big.data(), text, sizeof(luma_text));
    memcpy(big.data() + sizeof(luma_text), menu, strlen(menu));
    app.sendRaw(big.data(), big.size());
    f.pump();
    REQUIRE(shell.take(LUMA_INFO_MENU, &e));
    CHECK_EQ(e.window(), app.id);
    CHECK_EQ(e.as<luma_info_menu>().length, strlen(menu));
    CHECK(!memcmp(e.as<luma_info_menu>().text, menu, strlen(menu)));
    // The shell opens the menu and chooses "Save".
    luma_shell_menu_action act{};
    act.item = 0;
    shell.sendMsg(act, LUMA_SHELL_MENU_ACTION, app.id);
    act.item = 10;
    shell.sendMsg(act, LUMA_SHELL_MENU_ACTION, app.id);
    f.pump();
    CHECK(app.take(LUMA_MENU_OPENING));
    REQUIRE(app.take(LUMA_MENU_ACTION, &e));
    CHECK_EQ(e.as<luma_value>().value, 10);

    // Window actions.
    luma_shell_window sw{};
    sw.action = LUMA_ACT_FOCUS;
    shell.sendMsg(sw, LUMA_SHELL_WINDOW, early.gid(ew));
    f.settle();
    CHECK(f.server->focus == early.server(ew));
    sw.action = LUMA_ACT_MINIMIZE;
    shell.sendMsg(sw, LUMA_SHELL_WINDOW, early.gid(ew));
    f.settle();
    CHECK(early.wins[ew].state & LUMA_STATE_MINIMIZED);
    sw.action = LUMA_ACT_RESTORE;
    shell.sendMsg(sw, LUMA_SHELL_WINDOW, early.gid(ew));
    f.settle();
    CHECK(!(early.wins[ew].state & LUMA_STATE_MINIMIZED));
    CHECK(f.server->focus == early.server(ew));
    sw.action = LUMA_ACT_ZOOM;
    shell.sendMsg(sw, LUMA_SHELL_WINDOW, early.gid(ew));
    f.settle();
    CHECK(early.wins[ew].state & LUMA_STATE_ZOOMED);
    sw.action = LUMA_ACT_CLOSE;
    shell.sendMsg(sw, LUMA_SHELL_WINDOW, early.gid(ew));
    f.pump();
    CHECK(early.wins[ew].closed);
    // Application actions.
    luma_shell_app sa{};
    sa.action = LUMA_APP_HIDE;
    shell.sendMsg(sa, LUMA_SHELL_APP, app.id);
    f.settle();
    CHECK(!f.server->isShown(app.server(w)));
    sa.action = LUMA_APP_ACTIVATE;
    shell.sendMsg(sa, LUMA_SHELL_APP, app.id);
    f.settle();
    CHECK(f.server->isShown(app.server(w)));
    CHECK(f.server->focus == app.server(w));
    sa.action = LUMA_APP_QUIT;
    shell.sendMsg(sa, LUMA_SHELL_APP, app.id);
    f.pump();
    CHECK(app.take(LUMA_QUIT));
    // Gone windows and applications are reported.
    shell.clearEvents();
    uint32_t gone = app.gid(w);
    app.destroy(w);
    f.settle();
    REQUIRE(shell.take(LUMA_INFO_WINDOW_GONE, &e));
    CHECK_EQ(e.window(), gone);
    sa.action = LUMA_APP_KILL;
    shell.sendMsg(sa, LUMA_SHELL_APP, app.id);
    f.pump();
    CHECK(app.disconnected);
    REQUIRE(shell.take(LUMA_INFO_APP_GONE, &e));
    CHECK_EQ(e.window(), app.id);
}

TEST(open_request_reaches_the_running_instance)
{
    Fixture f;
    TestClient editor(f, "editor"), files(f, "files");
    uint32_t ew = editor.window(100, 100, 0xff111111, LUMA_KIND_NORMAL, kAll, 0, 0, 10, 10);
    uint32_t fw = files.window(100, 100, 0xff222222, LUMA_KIND_NORMAL, kAll, 0, 0, 200, 10);
    CHECK(f.server->focus == files.server(fw));
    const char payload[] = "/Users/ann/a.txt\0/Users/ann/b.txt";
    std::vector<uint8_t> raw(sizeof(luma_app_open) + sizeof(payload));
    luma_app_open* m = (luma_app_open*)raw.data();
    m->h.type = LUMA_APP_OPEN;
    strcpy(m->app_id, "editor");
    m->length = sizeof(payload);
    memcpy(m->payload, payload, sizeof(payload));
    files.sendRaw(raw.data(), raw.size());
    f.settle();
    Event e;
    REQUIRE(files.take(LUMA_OPEN_RESULT, &e));
    CHECK_EQ(e.as<luma_value>().value, 1);
    REQUIRE(editor.take(LUMA_OPEN, &e));
    CHECK_EQ(e.as<luma_app_open>().length, sizeof(payload));
    CHECK(!memcmp(e.as<luma_app_open>().payload, payload, sizeof(payload)));
    CHECK(f.server->focus == editor.server(ew));        // and it comes to the front
    // Not running: the caller has to start it.
    strcpy(m->app_id, "calculator");
    files.sendRaw(raw.data(), raw.size());
    f.pump();
    REQUIRE(files.take(LUMA_OPEN_RESULT, &e));
    CHECK_EQ(e.as<luma_value>().value, 0);
}

TEST(reserved_edges_shape_the_work_area)
{
    Fixture f;
    TestClient shell(f, "luma", 1), app(f, "a");
    uint32_t w = app.window(200, 150, 0xff333333, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 0);
    uint32_t panel = shell.window(640, 28, 0xffeeeeee, LUMA_KIND_PANEL, LUMA_WF_NO_FOCUS, 0, 0, 0, 0);
    uint32_t dock = shell.window(300, 60, 0xffdddddd, LUMA_KIND_DOCK, LUMA_WF_NO_FOCUS, 0, 0, 170, 420);
    app.clearEvents();
    luma_shell_reserve r{};
    r.edge = LUMA_EDGE_TOP;
    r.size = 28;
    shell.sendMsg(r, LUMA_SHELL_RESERVE, panel);
    r.edge = LUMA_EDGE_BOTTOM;
    r.size = 70;
    shell.sendMsg(r, LUMA_SHELL_RESERVE, dock);
    f.settle();
    CHECK(f.server->workArea == Rect(0, 28, 640, 382));
    Event e;
    REQUIRE(app.take(LUMA_SCREEN, &e));
    CHECK(app.screen.work.y == 28 && app.screen.work.h == 382);
    // The window that sat under the menu bar was moved out; zoom fills the work area.
    CHECK_EQ(app.wins[w].rect.y, 28);
    luma_window_state s{};
    s.set = LUMA_STATE_ZOOMED;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.settle();
    CHECK(app.wins[w].rect == Rect(0, 28, 640, 382));
    // Panel and dock are above ordinary windows, the desktop below.
    CHECK_EQ(f.pixel(300, 10), 0xeeeeee);
    CHECK_EQ(f.pixel(300, 440), 0xdddddd);
    // Full screen covers both.
    s = luma_window_state{};
    s.set = LUMA_STATE_FULLSCREEN;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.settle();
    CHECK_EQ(f.pixel(300, 10), 0x333333);
    CHECK_EQ(f.pixel(300, 440), 0x333333);
    s = luma_window_state{};
    s.clear = LUMA_STATE_FULLSCREEN;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.settle();
    CHECK_EQ(f.pixel(300, 10), 0xeeeeee);
    // The dock goes away: its edge is free again.
    shell.destroy(dock);
    f.settle();
    CHECK(f.server->workArea == Rect(0, 28, 640, 452));
    CHECK(app.wins[w].rect == Rect(0, 28, 640, 452));
    CHECK(f.verify());
}

TEST(minimise_flies_to_the_icon_rectangle)
{
    Fixture f;
    TestClient shell(f, "luma", 1), app(f, "a");
    uint32_t w = app.window(300, 200, 0xffcc0000, LUMA_KIND_NORMAL, kAll, 0, 0, 20, 20);
    luma_shell_icon_rect ir{};
    ir.rect = luma_rect{560, 420, 48, 48};
    shell.sendMsg(ir, LUMA_SHELL_ICON_RECT, app.gid(w));
    f.pump();
    f.server->setMinimized(app.server(w), true);
    f.advance(230);                             // near the end of 260 ms
    ws::Present p = f.server->presentation(app.server(w), f.server->now());
    Rect r = p.r.round();
    CHECK(r.x > 400 && r.y > 300);              // almost at the icon
    CHECK(r.w < 120);
    CHECK(p.r.w / p.r.h > 1.4f && p.r.w / p.r.h < 1.6f);       // uniform scale
    CHECK(p.opacity < 1.0f);                    // fading only at the very end
    f.advance(-0 + 0);
    f.settle();
    CHECK(!f.server->isShown(app.server(w)));
    CHECK(f.verify());
    // With the preference off it simply disappears.
    f.server->setMinimized(app.server(w), false);
    f.settle();
    f.setPref("desktop", "minimize_animation", "false");
    f.server->setMinimized(app.server(w), true);
    CHECK(!f.server->animating(app.server(w), f.server->now()));
}

TEST(capture_screen_window_and_region)
{
    Fixture f;
    TestClient shot(f, "screenshot", 2), app(f, "a");
    uint32_t w = app.window(100, 80, 0xff00aa55, LUMA_KIND_NORMAL, kAll, 0, 10, 50, 60);
    auto capture = [&](uint32_t window, Rect rect, bool cursor, Event* e) {
        luma_shell_capture m{};
        m.rect = rect.luma();
        m.include_cursor = cursor;
        shot.sendMsg(m, LUMA_SHELL_CAPTURE, window);
        f.pump();
        return shot.take(LUMA_CAPTURED, e);
    };
    auto pixels = [](const Event& e) {
        const luma_captured& c = e.as<luma_captured>();
        std::vector<uint32_t> px((size_t)c.width * c.height);
        if (pread(e.fd, px.data(), px.size() * 4, 0) != (ssize_t)(px.size() * 4)) px.clear();
        close(e.fd);
        return px;
    };
    Event e;
    // The whole screen.
    REQUIRE(capture(0, Rect(), false, &e));
    CHECK_EQ(e.as<luma_captured>().width, 640);
    CHECK_EQ(e.as<luma_captured>().height, 480);
    std::vector<uint32_t> px = pixels(e);
    REQUIRE(px.size() == 640u * 480);
    CHECK_EQ(px[100 * 640 + 100], 0xff00aa55);
    CHECK_EQ(px[5 * 640 + 5], ws::design::kBackdrop);
    // A region.
    REQUIRE(capture(0, Rect(60, 70, 30, 20), false, &e));
    CHECK_EQ(e.as<luma_captured>().width, 30);
    CHECK_EQ(e.as<luma_captured>().height, 20);
    px = pixels(e);
    REQUIRE(px.size() == 600);
    CHECK_EQ(px[0], 0xff00aa55);
    // With and without the pointer.
    f.move(300, 300);
    REQUIRE(capture(0, Rect(290, 290, 40, 40), true, &e));
    std::vector<uint32_t> with = pixels(e);
    REQUIRE(capture(0, Rect(290, 290, 40, 40), false, &e));
    std::vector<uint32_t> without = pixels(e);
    CHECK(with != without);
    for (uint32_t p : without) CHECK_EQ(p, ws::design::kBackdrop);
    // One window: its own pixels with a transparent rounded corner, no shadow.
    REQUIRE(capture(app.gid(w), Rect(), false, &e));
    CHECK_EQ(e.as<luma_captured>().width, 100);
    CHECK_EQ(e.as<luma_captured>().height, 80);
    px = pixels(e);
    REQUIRE(px.size() == 8000);
    CHECK_EQ(px[40 * 100 + 50], 0xff00aa55);
    CHECK_EQ(px[0], 0u);
    // A window that does not exist: an honest failure.
    REQUIRE(capture(4242, Rect(), false, &e));
    CHECK_EQ(e.as<luma_captured>().width, 0);
    CHECK(e.fd < 0);
    // Without the right: refused.
    luma_shell_capture m{};
    app.sendMsg(m, LUMA_SHELL_CAPTURE, 0);
    f.pump();
    CHECK(app.disconnected);
}

TEST(lock_screen_shuts_everything_else_out)
{
    Fixture f;
    TestClient login(f, "loginwindow", 0), shell(f, "luma", 1), app(f, "bank");
    shell.sendHeader(LUMA_SHELL_SUBSCRIBE);
    uint32_t w = app.window(300, 200, 0xffff0000, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    uint32_t panel = shell.window(640, 24, 0xffeeeeee, LUMA_KIND_PANEL, 0, 0, 0, 0, 0);
    (void)panel;
    luma_shell_hotkey hk{};
    hk.id = 1;
    hk.code = KEY_F4;
    shell.sendMsg(hk, LUMA_SHELL_HOTKEY);
    luma_window_create m{};
    m.kind = LUMA_KIND_LOCK;
    m.rect = luma_rect{0, 0, 640, 480};
    uint32_t lock = login.create(m);
    login.paint(lock, 0xff000080);
    f.settle();
    // Not locked yet: the lock window is not shown over the session ... it is a
    // layer of its own, so show it only with the lock.
    login.sendValue(LUMA_SHELL_LOCK, 0, 1);
    f.settle();
    CHECK(f.server->locked);
    for (int y = 0; y < 480; y += 40)
        for (int x = 0; x < 640; x += 40) CHECK_EQ(f.pixel(x, y), 0x000080);
    CHECK(f.server->focus == login.server(lock));
    CHECK(!(app.wins[w].state & LUMA_STATE_VISIBLE));
    CHECK(!(app.wins[w].state & LUMA_STATE_FOCUSED));
    // Input reaches only the lock screen.
    app.clearEvents();
    shell.clearEvents();
    login.clearEvents();
    f.click(200, 200);
    f.tap(KEY_P);
    f.tap(KEY_F4);
    f.chord({KEY_LEFTALT}, KEY_TAB);
    f.chord({KEY_LEFTCTRL, KEY_LEFTALT}, KEY_RIGHT);
    f.chord({KEY_LEFTMETA}, KEY_D);
    CHECK_EQ(app.count(LUMA_POINTER) + app.count(LUMA_KEY), 0);
    CHECK_EQ(shell.count(LUMA_HOTKEY) + shell.count(LUMA_SWITCHER), 0);
    CHECK(login.count(LUMA_KEY, lock) >= 2);
    CHECK(login.count(LUMA_POINTER, lock) >= 2);
    CHECK_EQ(f.server->workspace, 0);
    CHECK(!f.server->switcherOn);
    // Nothing of the session can be captured, activated or made visible.
    luma_shell_capture cap{};
    shell.sendMsg(cap, LUMA_SHELL_CAPTURE, app.gid(w));
    f.pump();
    Event e;
    REQUIRE(shell.take(LUMA_CAPTURED, &e));
    CHECK_EQ(e.as<luma_captured>().width, 0);
    shell.sendMsg(cap, LUMA_SHELL_CAPTURE, 0);
    f.pump();
    REQUIRE(shell.take(LUMA_CAPTURED, &e));
    std::vector<uint32_t> px(640u * 480);
    CHECK(pread(e.fd, px.data(), px.size() * 4, 0) == (ssize_t)(px.size() * 4));
    close(e.fd);
    bool leaked = false;
    for (uint32_t p : px) leaked = leaked || (p & 0xffffff) != 0x000080;
    CHECK(!leaked);
    luma_window_state s{};
    s.set = LUMA_STATE_FOCUSED;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    uint32_t extra = app.window(50, 50, 0xffffff00, LUMA_KIND_NORMAL, kAll, 0, 0, 10, 10);
    (void)extra;
    f.settle();
    CHECK(f.server->focus == login.server(lock));
    CHECK_EQ(f.pixel(20, 20), 0x000080);
    luma_shell_window sw{};
    sw.action = LUMA_ACT_FOCUS;
    shell.sendMsg(sw, LUMA_SHELL_WINDOW, app.gid(w));
    shell.sendValue(LUMA_SHELL_OVERVIEW, 0, LUMA_OVERVIEW_ALL);
    f.settle();
    CHECK(f.server->focus == login.server(lock));
    CHECK_EQ(f.server->overviewMode, LUMA_OVERVIEW_OFF);
    CHECK(f.verify());
    // The locker crashes: the screen stays locked (and empty) until it is back.
    login.sendValue(LUMA_SHELL_LOCK, 0, 0);
    f.settle();
    CHECK(!f.server->locked);
    CHECK_EQ(f.pixel(150, 150), 0xff0000);
    CHECK(f.server->focus != login.server(lock));
    CHECK(f.verify());
}

TEST(switcher_reports_and_commits)
{
    Fixture f;
    TestClient shell(f, "luma", 1), a(f, "a"), b(f, "b"), c(f, "c");
    shell.sendHeader(LUMA_SHELL_SUBSCRIBE);
    uint32_t wa = a.window(100, 100, 0xffff0000, LUMA_KIND_NORMAL, kAll, 0, 0, 10, 10);
    uint32_t wb = b.window(100, 100, 0xff00ff00, LUMA_KIND_NORMAL, kAll, 0, 0, 150, 10);
    uint32_t wc = c.window(100, 100, 0xff0000ff, LUMA_KIND_NORMAL, kAll, 0, 0, 300, 10);
    f.settle();
    shell.clearEvents();
    c.clearEvents();
    // Alt+Tab, Tab, release: two steps back in the order of use.
    f.key(KEY_LEFTALT, true);
    f.tap(KEY_TAB);
    Event e;
    REQUIRE(shell.take(LUMA_SWITCHER, &e));
    CHECK_EQ(e.as<luma_switcher>().action, 1);
    CHECK_EQ(e.window(), c.gid(wc));            // starts at the key window
    REQUIRE(shell.take(LUMA_SWITCHER, &e));
    CHECK_EQ(e.as<luma_switcher>().action, 2);
    CHECK_EQ(e.window(), b.gid(wb));
    f.tap(KEY_TAB);
    REQUIRE(shell.take(LUMA_SWITCHER, &e));
    CHECK_EQ(e.window(), a.gid(wa));
    CHECK(f.server->focus == c.server(wc));     // nothing changes before the commit
    f.key(KEY_LEFTSHIFT, true);
    f.tap(KEY_TAB);
    f.key(KEY_LEFTSHIFT, false);
    REQUIRE(shell.take(LUMA_SWITCHER, &e));
    CHECK_EQ(e.as<luma_switcher>().action, 3);
    CHECK_EQ(e.window(), b.gid(wb));
    f.key(KEY_LEFTALT, false);
    REQUIRE(shell.take(LUMA_SWITCHER, &e));
    CHECK_EQ(e.as<luma_switcher>().action, 4);
    CHECK(f.server->focus == b.server(wb));
    // The Tab presses never reached the application.
    while (c.take(LUMA_KEY, &e)) CHECK(e.as<luma_key>().code != KEY_TAB);
    // Escape cancels; minimised windows can be chosen and come back.
    f.server->setMinimized(a.server(wa), true);
    f.settle();
    f.key(KEY_LEFTALT, true);
    f.tap(KEY_TAB);
    f.tap(KEY_ESC);
    f.key(KEY_LEFTALT, false);
    shell.take(LUMA_SWITCHER);
    shell.take(LUMA_SWITCHER);
    REQUIRE(shell.take(LUMA_SWITCHER, &e));
    CHECK_EQ(e.as<luma_switcher>().action, 5);
    CHECK(f.server->focus == b.server(wb));
    f.key(KEY_LEFTALT, true);
    f.tap(KEY_TAB);
    f.tap(KEY_TAB);
    f.key(KEY_LEFTALT, false);
    f.settle();
    CHECK(f.server->focus == a.server(wa));
    CHECK(!(a.wins[wa].state & LUMA_STATE_MINIMIZED));
}

TEST(overview_lays_out_selects_and_moves)
{
    Fixture f(800, 600);
    TestClient shell(f, "luma", 1), a(f, "a"), b(f, "b");
    uint32_t w1 = a.window(400, 300, 0xffff0000, LUMA_KIND_NORMAL, kAll, 0, 0, 50, 50);
    uint32_t w2 = a.window(400, 300, 0xff00ff00, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    uint32_t w3 = b.window(300, 400, 0xff0000ff, LUMA_KIND_NORMAL, kAll, 0, 0, 150, 150);
    f.settle();
    shell.sendValue(LUMA_SHELL_OVERVIEW, 0, LUMA_OVERVIEW_ALL);
    f.advance(120);
    CHECK(f.server->animating(a.server(w1), f.server->now()));
    CHECK(f.verify());                          // mid-flight
    f.settle();
    // Every window has its own place on screen, none overlaps another.
    std::vector<Rect> rects;
    for (ws::Window* w : {a.server(w1), a.server(w2), b.server(w3)}) {
        Rect r = f.server->presentation(w, f.server->now()).r.round();
        CHECK(Rect(0, 0, 800, 600).contains(r));
        CHECK(r.w < w->rect.w);                 // scaled down, proportions kept
        CHECK(abs(r.w * w->rect.h - r.h * w->rect.w) < 2 * w->rect.w);
        for (const Rect& o : rects) CHECK(!o.intersects(r));
        rects.push_back(r);
    }
    CHECK_EQ(f.pixel(rects[0].x + rects[0].w / 2, rects[0].y + rects[0].h / 2), 0xff0000);
    CHECK_EQ(f.pixel(rects[2].x + rects[2].w / 2, rects[2].y + rects[2].h / 2), 0x0000ff);
    CHECK(f.verify());
    // The applications get no input while it is open.
    a.clearEvents();
    f.move(rects[0].x + 10, rects[0].y + 10);
    f.tap(KEY_Q);
    CHECK_EQ(a.count(LUMA_POINTER) + a.count(LUMA_KEY), 0);
    f.settle();
    CHECK(f.verify());                          // with the highlight ring
    // A click chooses a window and closes the overview.
    f.click(rects[0].x + 10, rects[0].y + 10);
    f.settle();
    CHECK_EQ(f.server->overviewMode, LUMA_OVERVIEW_OFF);
    CHECK(f.server->focus == a.server(w1));
    CHECK(a.server(w1)->rect == Rect(50, 50, 400, 300));
    CHECK_EQ(f.pixel(60, 60), 0xff0000);
    CHECK(f.verify());

    // Windows of one application only.
    shell.sendValue(LUMA_SHELL_OVERVIEW, 0, LUMA_OVERVIEW_APP);
    f.settle();
    CHECK(f.server->presentation(b.server(w3), f.server->now()).opacity == 0.0f);
    CHECK(f.server->presentation(a.server(w2), f.server->now()).opacity == 1.0f);
    f.tap(KEY_ESC);
    f.settle();
    CHECK_EQ(f.server->overviewMode, LUMA_OVERVIEW_OFF);
    CHECK(f.server->focus == a.server(w1));

    // Dragging a window onto a workspace of the strip moves it there.
    f.chord({KEY_LEFTCTRL, KEY_LEFTALT}, KEY_UP);
    f.settle();
    CHECK_EQ(f.server->overviewMode, LUMA_OVERVIEW_ALL);
    Rect slot = f.server->presentation(b.server(w3), f.server->now()).r.round();
    REQUIRE(f.server->overview && f.server->overview->spaces.size() == 3);
    Rect space = f.server->overview->spaces[2];
    f.move(slot.x + slot.w / 2, slot.y + slot.h / 2);
    f.press();
    f.move(slot.x + slot.w / 2 + 30, slot.y + slot.h / 2 - 30);
    f.move(space.x + space.w / 2, space.y + space.h / 2);
    f.settle();
    CHECK(f.verify());                          // while it is in the hand
    f.release();
    f.settle();
    CHECK_EQ(b.server(w3)->workspace, 2);
    CHECK_EQ(f.server->overviewMode, LUMA_OVERVIEW_ALL);
    CHECK_EQ(f.server->overview->slots.size(), 2);
    CHECK(f.verify());
    // Clicking a workspace goes there.
    f.click(space.x + 5, space.y + 5);
    f.settle();
    CHECK_EQ(f.server->overviewMode, LUMA_OVERVIEW_OFF);
    CHECK_EQ(f.server->workspace, 2);
    CHECK(f.server->focus == b.server(w3));
    CHECK(f.verify());

    // Show desktop: everything slides away and comes back.
    f.server->setWorkspace(0);
    f.settle();
    f.chord({KEY_LEFTMETA}, KEY_D);
    f.settle();
    CHECK(f.server->showDesktop);
    CHECK_EQ(f.pixel(60, 60), ws::design::kBackdrop & 0xffffff);
    CHECK(!f.server->focus || !f.server->isManaged(f.server->focus));
    CHECK(f.verify());
    f.chord({KEY_LEFTMETA}, KEY_D);
    f.settle();
    CHECK(!f.server->showDesktop);
    CHECK(f.pixel(60, 60) != (ws::design::kBackdrop & 0xffffff));
    CHECK(f.server->focus != nullptr);
    CHECK(f.verify());
}
