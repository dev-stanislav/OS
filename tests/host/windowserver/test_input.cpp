// Keyboard layouts, repeat, modifiers, pointer details, hotkeys, idle, ping.
#include "harness.h"

using namespace wstest;
using ws::Rect;

namespace {
std::string typed(TestClient& c)
{
    std::string out;
    Event e;
    while (c.take(LUMA_KEY, &e))
        if (e.as<luma_key>().down) out += e.as<luma_key>().text;
    return out;
}
}  // namespace

TEST(ukrainian_layout_and_switching)
{
    Fixture f;
    TestClient shell(f, "luma", 1), app(f, "a");
    shell.sendHeader(LUMA_SHELL_SUBSCRIBE);
    app.window(100, 100);
    Event e;
    REQUIRE(shell.take(LUMA_INFO_LAYOUT, &e));
    CHECK_EQ(e.as<luma_layout>().count, 2);
    CHECK_EQ(e.as<luma_layout>().current, 0);
    CHECK(!strcmp(e.as<luma_layout>().names[0], "US"));
    CHECK(!strcmp(e.as<luma_layout>().names[1], "UA"));

    // Alt+Shift pressed and released without another key switches.
    app.clearEvents();
    f.key(KEY_LEFTALT, true);
    f.key(KEY_LEFTSHIFT, true);
    f.key(KEY_LEFTSHIFT, false);
    f.key(KEY_LEFTALT, false);
    REQUIRE(shell.take(LUMA_INFO_LAYOUT, &e));
    CHECK_EQ(e.as<luma_layout>().current, 1);
    app.clearEvents();
    // "Привіт, ґанку": standard Ukrainian, ґ through AltGr+г.
    f.key(KEY_LEFTSHIFT, true);
    f.tap(KEY_G);
    f.key(KEY_LEFTSHIFT, false);
    for (uint32_t k : {KEY_H, KEY_B, KEY_D, KEY_S, KEY_N}) f.tap(k);
    f.key(KEY_LEFTSHIFT, true);
    f.tap(KEY_SLASH);                           // comma
    f.key(KEY_LEFTSHIFT, false);
    f.tap(KEY_SPACE);
    f.key(KEY_RIGHTALT, true);
    f.tap(KEY_U);
    f.key(KEY_RIGHTALT, false);
    for (uint32_t k : {KEY_F, KEY_Y, KEY_R, KEY_E}) f.tap(k);
    CHECK(typed(app) == "Привіт, ґанку");
    // The apostrophe, the hryvnia sign, ї and є; the ISO key gives ґ too.
    f.tap(KEY_GRAVE);
    f.key(KEY_LEFTSHIFT, true);
    f.tap(KEY_GRAVE);
    f.tap(KEY_3);
    f.key(KEY_LEFTSHIFT, false);
    f.tap(KEY_RIGHTBRACE);
    f.tap(KEY_APOSTROPHE);
    f.tap(KEY_102ND);
    CHECK(typed(app) == "'₴№їєґ");
    // `base` stays the US letter, so Ctrl+С is still Ctrl+C; shortcuts do not type.
    f.key(KEY_LEFTCTRL, true);
    f.key(KEY_C, true);
    f.key(KEY_C, false);
    f.key(KEY_LEFTCTRL, false);
    bool found = false;
    while (app.take(LUMA_KEY, &e)) {
        const luma_key& k = e.as<luma_key>();
        if (k.code != KEY_C || !k.down) continue;
        found = true;
        CHECK_EQ(k.base, 'c');
        CHECK_EQ(k.sym, 0x441);                 // с
        CHECK_EQ(k.mods, LUMA_MOD_CTRL);
        CHECK(!strcmp(k.text, ""));
    }
    CHECK(found);
    // A chord with another key in between does not switch (Alt+Shift+Tab ...).
    shell.clearEvents();
    f.key(KEY_LEFTALT, true);
    f.key(KEY_LEFTSHIFT, true);
    f.tap(KEY_X);
    f.key(KEY_LEFTSHIFT, false);
    f.key(KEY_LEFTALT, false);
    CHECK_EQ(shell.count(LUMA_INFO_LAYOUT), 0);
    // The shell sets the layout directly; the preference changes chord and list.
    luma_layout set{};
    set.current = 0;
    shell.sendMsg(set, LUMA_SHELL_LAYOUT);
    f.pump();
    REQUIRE(shell.take(LUMA_INFO_LAYOUT, &e));
    CHECK_EQ(e.as<luma_layout>().current, 0);
    f.setPref("input", "switch", "super_space");
    f.chord({KEY_LEFTMETA}, KEY_SPACE);
    REQUIRE(shell.take(LUMA_INFO_LAYOUT, &e));
    CHECK_EQ(e.as<luma_layout>().current, 1);
    f.setPref("input", "layouts", "ua");
    REQUIRE(shell.take(LUMA_INFO_LAYOUT, &e));
    CHECK_EQ(e.as<luma_layout>().count, 1);
    CHECK(!strcmp(e.as<luma_layout>().names[0], "UA"));
}

TEST(caps_lock_and_key_repeat)
{
    Fixture f;
    TestClient app(f, "a");
    app.window(100, 100);
    app.clearEvents();
    f.tap(KEY_CAPSLOCK);
    CHECK(f.server->capsLock);
    f.tap(KEY_A);
    f.tap(KEY_1);                               // digits are not affected
    f.key(KEY_LEFTSHIFT, true);
    f.tap(KEY_B);                               // Shift undoes Caps Lock
    f.key(KEY_LEFTSHIFT, false);
    CHECK(typed(app) == "A1b");
    f.tap(KEY_CAPSLOCK);
    CHECK(!f.server->capsLock);

    // Repeat: after the delay, at the configured rate, as down = 2.
    f.setPref("input", "repeat_delay", "300");
    f.setPref("input", "repeat_rate", "20");
    app.clearEvents();
    f.key(KEY_X, true);
    f.advance(280);
    CHECK_EQ(app.count(LUMA_KEY), 1);
    f.advance(40);
    CHECK_EQ(app.count(LUMA_KEY), 2);
    f.advance(500);                             // 20 per second: ten more
    int repeats = 0;
    Event e;
    while (app.take(LUMA_KEY, &e))
        if (e.as<luma_key>().down == 2) {
            repeats++;
            CHECK(!strcmp(e.as<luma_key>().text, "x"));
        }
    CHECK(repeats >= 10 && repeats <= 12);
    f.key(KEY_X, false);
    app.clearEvents();
    f.advance(500);
    CHECK_EQ(app.count(LUMA_KEY), 0);
    // Modifiers do not repeat.
    f.key(KEY_LEFTSHIFT, true);
    f.advance(1000);
    CHECK_EQ(app.count(LUMA_KEY), 1);
    f.key(KEY_LEFTSHIFT, false);
}

TEST(pointer_clicks_scroll_and_handedness)
{
    Fixture f;
    TestClient app(f, "a");
    uint32_t w = app.window(300, 300, 0xff555555, LUMA_KIND_NORMAL, 0, 0, 0, 100, 100);
    auto clicks = [&]() {
        Event e;
        uint32_t n = 0;
        while (app.take(LUMA_POINTER, &e, w))
            if (e.as<luma_pointer>().kind == LUMA_POINTER_DOWN) n = e.as<luma_pointer>().clicks;
        return n;
    };
    f.click(200, 200);
    CHECK_EQ(clicks(), 1);
    f.advance(100);
    f.click(201, 201);                          // within time and distance: double
    CHECK_EQ(clicks(), 2);
    f.advance(100);
    f.click(201, 201);
    CHECK_EQ(clicks(), 3);
    f.advance(100);
    f.click(230, 201);                          // too far away: a new single click
    CHECK_EQ(clicks(), 1);
    f.advance(600);
    f.click(230, 201);                          // too late
    CHECK_EQ(clicks(), 1);
    f.advance(600);

    // Enter, leave, and the implicit grab: moves outside still arrive until release.
    app.clearEvents();
    f.move(50, 50);
    Event e;
    bool leave = false;
    while (app.take(LUMA_POINTER, &e)) leave = leave || e.as<luma_pointer>().kind == LUMA_POINTER_LEAVE;
    CHECK(leave);
    f.move(150, 150);
    f.press();
    f.move(20, 20);
    app.clearEvents();
    f.move(10, 10);
    REQUIRE(app.take(LUMA_POINTER, &e, w));
    CHECK_EQ(e.as<luma_pointer>().kind, LUMA_POINTER_MOVE);
    CHECK_EQ(e.as<luma_pointer>().x, -90);
    CHECK_EQ(e.as<luma_pointer>().buttons, 1);
    f.release();
    bool up = false;
    leave = false;
    while (app.take(LUMA_POINTER, &e)) {
        up = up || e.as<luma_pointer>().kind == LUMA_POINTER_UP;
        leave = leave || e.as<luma_pointer>().kind == LUMA_POINTER_LEAVE;
    }
    CHECK(up && leave);

    // Wheel: one click away from the user scrolls three lines towards the start.
    f.move(200, 200);
    app.clearEvents();
    f.server->inputScroll(1, 0);
    f.pump();
    REQUIRE(app.take(LUMA_SCROLL, &e, w));
    CHECK(e.as<luma_scroll>().dy == -3.0f);
    CHECK_EQ(e.as<luma_scroll>().x, 100);
    f.setPref("input", "natural_scroll", "true");
    f.setPref("input", "scroll_speed", "1");
    f.server->inputScroll(1, 2);
    f.pump();
    REQUIRE(app.take(LUMA_SCROLL, &e, w));
    CHECK(e.as<luma_scroll>().dy == 1.0f);
    CHECK(e.as<luma_scroll>().dx == -2.0f);

    // Left-handed: the buttons change places.
    f.setPref("input", "left_handed", "true");
    app.clearEvents();
    f.server->inputButton(2, true);
    f.pump();
    f.server->inputButton(2, false);
    f.pump();
    uint32_t button = 0;
    while (app.take(LUMA_POINTER, &e, w))
        if (e.as<luma_pointer>().kind == LUMA_POINTER_DOWN) button = e.as<luma_pointer>().button;
    CHECK_EQ(button, 1);
    f.setPref("input", "left_handed", "false");

    // Relative movement: speed and acceleration.
    f.server->inputPosition(100, 100);
    f.server->inputMotion(3, 0);                // slow: exact
    CHECK_EQ(f.server->px, 103);
    f.server->inputMotion(40, 0);               // fast: further than it moved
    CHECK(f.server->px > 103 + 40);
    f.setPref("input", "pointer_speed", "2.0");
    f.server->inputPosition(100, 100);
    f.server->inputMotion(3, 0);
    CHECK_EQ(f.server->px, 106);
    // The pointer never leaves the screen.
    f.server->inputMotion(-100000, -100000);
    CHECK_EQ(f.server->px, 0);
    CHECK_EQ(f.server->py, 0);
    f.server->inputPosition(1e9, 1e9);
    CHECK_EQ(f.server->px, 639);
    CHECK_EQ(f.server->py, 479);

    // Input regions: outside them the window lets the pointer through.
    f.setPref("input", "pointer_speed", "1.0");
    TestClient below(f, "below");
    uint32_t bw = below.window(100, 100, 0xff0000ff, LUMA_KIND_NORMAL, 0, 0, 0, 420, 100);
    uint8_t raw[sizeof(luma_window_input) + sizeof(luma_rect)] = {0};
    luma_window_input* in = (luma_window_input*)raw;
    in->h = luma_header{LUMA_WINDOW_INPUT, 0, w};
    in->count = 1;
    in->rects[0] = luma_rect{0, 0, 100, 100};
    f.server->setRect(app.server(w), Rect(300, 50, 300, 300), false);
    f.server->activate(app.server(w));
    app.sendRaw(raw, sizeof(raw));
    f.settle();
    below.clearEvents();
    f.click(450, 150);                          // inside `app`, outside its input region
    bool got = false;
    while (below.take(LUMA_POINTER, &e, bw)) got = got || e.as<luma_pointer>().kind == LUMA_POINTER_DOWN;
    CHECK(got);
}

TEST(cursor_shapes)
{
    Fixture f;
    TestClient app(f, "a");
    uint32_t w = app.window(200, 200, 0xff555555, LUMA_KIND_NORMAL, 0, 0, 0, 100, 100);
    f.move(150, 150);
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_ARROW);
    app.sendValue(LUMA_SET_CURSOR, w, LUMA_CURSOR_TEXT);
    f.pump();
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_TEXT);
    f.move(20, 20);                             // off the window: the arrow again
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_ARROW);
    f.move(150, 150);
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_TEXT);
    app.sendValue(LUMA_SET_CURSOR, w, LUMA_CURSOR_HIDDEN);
    f.pump();
    f.settle();
    // Hidden: the screen under the pointer is exactly the window.
    const ws::Surface* front = f.server->backend->front();
    REQUIRE(front != nullptr);
    CHECK_EQ(front->pixels[150 * front->stride + 150] & 0xffffff, 0x555555);
    app.sendValue(LUMA_SET_CURSOR, w, LUMA_CURSOR_ARROW);
    f.pump();
    f.settle();
    // Shown: the display has the pointer, the composed frame below it has not.
    bool differs = false;
    for (int y = 150; y < 170; y++)
        for (int x = 150; x < 170; x++)
            differs = differs || (front->pixels[y * front->stride + x] & 0xffffff) != f.pixel(x, y);
    CHECK(differs);
    CHECK_EQ(f.pixel(152, 153), 0x555555);
    // Moving the pointer restores what was under it.
    f.move(400, 400);
    f.settle();
    for (int y = 150; y < 170; y++)
        for (int x = 150; x < 170; x++)
            CHECK_EQ(front->pixels[y * front->stride + x] & 0xffffff, 0x555555);
    app.sendValue(LUMA_SET_CURSOR, w, 999);
    f.pump();
    CHECK(app.disconnected);
}

TEST(hotkeys_and_super_tap)
{
    Fixture f;
    TestClient shell(f, "luma", 1), app(f, "a");
    app.window(100, 100);
    luma_shell_hotkey hk{};
    hk.id = 7;
    hk.code = KEY_SPACE;
    hk.mods = LUMA_MOD_CTRL;
    shell.sendMsg(hk, LUMA_SHELL_HOTKEY);
    hk.id = 8;
    hk.code = KEY_LEFTMETA;
    hk.mods = 0;
    shell.sendMsg(hk, LUMA_SHELL_HOTKEY);
    hk.id = 9;                                  // overrides the built-in Super+Left
    hk.code = KEY_LEFT;
    hk.mods = LUMA_MOD_SUPER;
    shell.sendMsg(hk, LUMA_SHELL_HOTKEY);
    f.pump();
    app.clearEvents();
    f.key(KEY_LEFTCTRL, true);
    f.key(KEY_SPACE, true);
    Event e;
    REQUIRE(shell.take(LUMA_HOTKEY, &e));
    CHECK_EQ(e.as<luma_shell_hotkey>().id, 7);
    CHECK_EQ(e.as<luma_shell_hotkey>().down, 1);
    f.key(KEY_LEFTCTRL, false);                 // modifier first: the release still arrives
    f.key(KEY_SPACE, false);
    REQUIRE(shell.take(LUMA_HOTKEY, &e));
    CHECK_EQ(e.as<luma_shell_hotkey>().down, 0);
    // The application saw the modifier, but nothing of the hotkey itself.
    while (app.take(LUMA_KEY, &e)) CHECK_EQ(e.as<luma_key>().code, KEY_LEFTCTRL);
    // Without the modifier it is an ordinary key.
    f.tap(KEY_SPACE);
    CHECK_EQ(shell.count(LUMA_HOTKEY), 0);
    CHECK_EQ(app.count(LUMA_KEY), 2);

    // Tapping Super alone; Super+key is not a tap.
    f.tap(KEY_LEFTMETA);
    REQUIRE(shell.take(LUMA_HOTKEY, &e));
    CHECK_EQ(e.as<luma_shell_hotkey>().id, 8);
    CHECK(shell.take(LUMA_HOTKEY, &e) && e.as<luma_shell_hotkey>().down == 0);
    f.chord({KEY_LEFTMETA}, KEY_LEFT);
    REQUIRE(shell.take(LUMA_HOTKEY, &e));
    CHECK_EQ(e.as<luma_shell_hotkey>().id, 9);
    shell.take(LUMA_HOTKEY);
    CHECK_EQ(shell.count(LUMA_HOTKEY), 0);      // no tap event after a chord
    CHECK(f.server->stack[0]->snap == ws::Snap::None);      // the built-in did not run
    // Removing a hotkey (code 0) gives the key back.
    hk.id = 7;
    hk.code = 0;
    shell.sendMsg(hk, LUMA_SHELL_HOTKEY);
    f.pump();
    f.chord({KEY_LEFTCTRL}, KEY_SPACE);
    CHECK_EQ(shell.count(LUMA_HOTKEY), 0);
    // Hotkeys go away with their owner.
    CHECK_EQ(f.server->hotkeys.size(), 2);
}

TEST(idle_reports_and_inhibit)
{
    Fixture f;
    TestClient shell(f, "luma", 1), app(f, "a");
    shell.sendHeader(LUMA_SHELL_SUBSCRIBE);
    f.pump();
    f.move(10, 10);
    shell.clearEvents();
    f.advance(59000);
    CHECK_EQ(shell.count(LUMA_IDLE), 0);
    f.advance(2000);
    Event e;
    REQUIRE(shell.take(LUMA_IDLE, &e));
    CHECK_EQ(e.as<luma_idle>().seconds, 60);
    f.advance(60000);
    REQUIRE(shell.take(LUMA_IDLE, &e));
    CHECK_EQ(e.as<luma_idle>().seconds, 120);
    f.move(20, 20);                             // activity: reported once
    REQUIRE(shell.take(LUMA_IDLE, &e));
    CHECK_EQ(e.as<luma_idle>().seconds, 0);
    f.move(30, 30);
    CHECK_EQ(shell.count(LUMA_IDLE), 0);
    // A playing video keeps the session awake.
    app.sendValue(LUMA_IDLE_INHIBIT, 0, 1);
    f.pump();
    f.advance(130000);
    CHECK_EQ(shell.count(LUMA_IDLE), 0);
    app.sendValue(LUMA_IDLE_INHIBIT, 0, 0);
    f.pump();
    f.advance(1000);
    CHECK(shell.take(LUMA_IDLE));
}

TEST(ping_detects_a_hung_application)
{
    Fixture f;
    TestClient shell(f, "luma", 1), app(f, "hung");
    shell.sendHeader(LUMA_SHELL_SUBSCRIBE);
    uint32_t w = app.window(200, 200, 0xff555555, LUMA_KIND_NORMAL, 0, 0, 0, 100, 100);
    (void)w;
    f.advance(2000);
    shell.clearEvents();
    // The application stops reading; the user clicks into its window.
    for (size_t i = 0; i < f.clients.size(); i++)
        if (f.clients[i] == &app) f.clients.erase(f.clients.begin() + (long)i);
    f.click(150, 150);
    f.advance(2500);
    CHECK_EQ(shell.count(LUMA_INFO_APP), 0);
    f.advance(1000);
    Event e;
    REQUIRE(shell.take(LUMA_INFO_APP, &e));
    CHECK_EQ(e.as<luma_info_app>().responding, 0);
    CHECK(!strcmp(e.as<luma_info_app>().app_id, "hung"));
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_WAIT);
    // It wakes up and answers: all is well again.
    f.clients.push_back(&app);
    f.pump();
    REQUIRE(shell.take(LUMA_INFO_APP, &e));
    CHECK_EQ(e.as<luma_info_app>().responding, 1);
    f.move(151, 151);
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_ARROW);
}
