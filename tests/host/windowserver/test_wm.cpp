// Placement, states, modal dialogs, popups, moving, resizing, snapping,
// workspaces.
#include "harness.h"

using namespace wstest;
using ws::Rect;

static const uint32_t kAll = LUMA_WF_RESIZABLE | LUMA_WF_MINIMIZABLE | LUMA_WF_CLOSABLE | LUMA_WF_ZOOMABLE;

TEST(placement_cascade_and_limits)
{
    Fixture f;
    TestClient app(f, "a");
    uint32_t w1 = app.window(200, 100), w2 = app.window(200, 100), w3 = app.window(200, 100);
    Rect r1 = app.wins[w1].rect, r2 = app.wins[w2].rect, r3 = app.wins[w3].rect;
    CHECK_EQ(r1.x, 220);
    CHECK_EQ(r1.y, 190);
    CHECK_EQ(r2.x - r1.x, 24);                  // DESIGN.md: 24 px right and down
    CHECK_EQ(r2.y - r1.y, 24);
    CHECK_EQ(r3.x - r2.x, 24);

    // Sizes are clamped to the limits the client gave.
    luma_window_create m{};
    m.kind = LUMA_KIND_NORMAL;
    m.flags = kAll;
    m.rect = luma_rect{LUMA_AUTO, LUMA_AUTO, 50, 900};
    m.min_w = 120;
    m.max_h = 300;
    uint32_t w4 = app.create(m);
    CHECK_EQ(app.wins[w4].rect.w, 120);
    CHECK_EQ(app.wins[w4].rect.h, 300);

    // A dialog is centred over its parent.
    uint32_t d = app.window(100, 60, 0xffffffff, LUMA_KIND_DIALOG, 0, w1);
    Rect dr = app.wins[d].rect;
    CHECK_EQ(dr.x + dr.w / 2, r1.x + r1.w / 2);
    CHECK(dr.y >= r1.y && dr.bottom() <= r1.bottom());

    // A position asked for off screen is pulled back so the title stays reachable.
    uint32_t w5 = app.window(200, 100, 0xff111111, LUMA_KIND_NORMAL, kAll, 0, 0, 5000, -400);
    Rect r5 = app.wins[w5].rect;
    CHECK(r5.x <= 640 - ws::design::kMinVisible);
    CHECK(r5.y >= 0);
}

TEST(modal_dialog_blocks_its_parent)
{
    Fixture f;
    TestClient app(f, "a");
    uint32_t parent = app.window(300, 200, 0xff202020, LUMA_KIND_NORMAL, kAll, 0, 0, 50, 50);
    uint32_t dialog = app.window(120, 80, 0xffeeeeee, LUMA_KIND_DIALOG, LUMA_WF_MODAL, parent);
    CHECK(f.server->focus == app.server(dialog));
    CHECK(app.wins[parent].state & LUMA_STATE_BLOCKED);
    CHECK(f.server->layerOf(app.server(dialog)) == f.server->layerOf(app.server(parent)));

    // A click on the parent does not reach it; the dialog keeps the keyboard and flashes.
    app.clearEvents();
    f.click(60, 60);
    Event e;
    bool parentGotPress = false;
    while (app.take(LUMA_POINTER, &e, parent))
        if (e.as<luma_pointer>().kind == LUMA_POINTER_DOWN) parentGotPress = true;
    CHECK(!parentGotPress);
    CHECK(f.server->focus == app.server(dialog));
    CHECK(app.server(dialog)->flashStart != 0);
    f.settle();
    CHECK(f.verify());
    // Keys go to the dialog.
    app.clearEvents();
    f.tap(KEY_A);
    CHECK(app.count(LUMA_KEY, dialog) == 2);
    CHECK(app.count(LUMA_KEY, parent) == 0);

    // Closing the dialog unblocks and refocuses the parent.
    app.destroy(dialog);
    f.settle();
    CHECK(!(app.wins[parent].state & LUMA_STATE_BLOCKED));
    CHECK(f.server->focus == app.server(parent));
}

TEST(popups_place_flip_and_dismiss)
{
    Fixture f;
    TestClient app(f, "a"), other(f, "b");
    uint32_t w = app.window(300, 200, 0xff404040, LUMA_KIND_NORMAL, kAll, 0, 0, 300, 250);
    uint32_t ow = other.window(100, 100, 0xff0000aa, LUMA_KIND_NORMAL, kAll, 0, 0, 10, 10);
    f.click(350, 300);                          // focus back to `app`
    Rect wr = app.wins[w].rect;

    luma_window_create m{};
    m.kind = LUMA_KIND_POPUP;
    m.parent = w;
    m.rect = luma_rect{0, 0, 150, 100};
    m.anchor = luma_rect{20, 30, 60, 20};
    m.side = LUMA_BELOW;
    uint32_t menu = app.create(m);
    app.paint(menu, 0xffcccccc);
    f.settle();
    Rect mr = app.server(menu)->rect;
    CHECK_EQ(mr.x, wr.x + 20);
    CHECK_EQ(mr.y, wr.y + 50);                  // below the anchor
    CHECK(f.server->focus == app.server(w));    // menus do not take the key window
    CHECK(f.server->layerOf(app.server(menu)) > f.server->layerOf(app.server(w)));

    // No room below: it flips above the anchor.
    m.anchor = luma_rect{20, 180, 60, 20};
    m.rect = luma_rect{0, 0, 150, 120};
    uint32_t low = app.create(m);
    app.paint(low, 0xffdddddd);
    f.settle();
    CHECK_EQ(app.server(low)->rect.bottom(), wr.y + 180);
    app.destroy(low);

    // A submenu to the right that would leave the screen flips to the left.
    luma_window_create sm{};
    sm.kind = LUMA_KIND_POPUP;
    sm.parent = menu;
    sm.rect = luma_rect{0, 0, 250, 60};
    sm.anchor = luma_rect{0, 10, 150, 20};
    sm.side = LUMA_RIGHT;
    uint32_t sub = app.create(sm);
    app.paint(sub, 0xffbbbbbb);
    f.settle();
    Rect sr = app.server(sub)->rect;
    CHECK_EQ(sr.right(), mr.x);                 // 320 + 150 + 250 > 640
    CHECK_EQ(sr.y, mr.y + 10);

    // A press inside the parent menu closes only the submenu.
    f.click(mr.x + 140, mr.y + 90);
    CHECK(app.wins[sub].popupDone);
    CHECK(!app.wins[menu].popupDone);
    CHECK(!f.server->isShown(app.server(sub)));

    // Escape closes one level; the key does not reach the application.
    app.clearEvents();
    f.tap(KEY_ESC);
    CHECK(app.wins[menu].popupDone);
    CHECK_EQ(app.count(LUMA_KEY), 0);

    // A press outside closes the menu; inside the same application it is swallowed.
    app.wins[menu].popupDone = false;
    luma_window_state vis{};
    vis.set = LUMA_STATE_VISIBLE;
    app.sendMsg(vis, LUMA_WINDOW_STATE, menu);
    f.settle();
    CHECK(f.server->isShown(app.server(menu)));
    app.clearEvents();
    f.click(wr.x + 250, wr.y + 190);
    CHECK(app.wins[menu].popupDone);
    Event e;
    bool press = false;
    while (app.take(LUMA_POINTER, &e, w))
        if (e.as<luma_pointer>().kind == LUMA_POINTER_DOWN) press = true;
    CHECK(!press);

    // In another application the press closes the menu and is delivered there.
    app.wins[menu].popupDone = false;
    app.sendMsg(vis, LUMA_WINDOW_STATE, menu);
    f.settle();
    other.clearEvents();
    f.click(50, 50);
    CHECK(app.wins[menu].popupDone);
    press = false;
    while (other.take(LUMA_POINTER, &e, ow))
        if (e.as<luma_pointer>().kind == LUMA_POINTER_DOWN) press = true;
    CHECK(press);
    f.settle();
    CHECK(f.verify());
}

TEST(popup_with_grab_gets_the_keys_and_tooltips_get_nothing)
{
    Fixture f;
    TestClient app(f, "a");
    uint32_t w = app.window(300, 200, 0xff404040, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    luma_window_create m{};
    m.kind = LUMA_KIND_POPUP;
    m.flags = LUMA_WF_GRAB;
    m.parent = w;
    m.rect = luma_rect{0, 0, 100, 80};
    m.anchor = luma_rect{10, 10, 10, 10};
    uint32_t menu = app.create(m);
    app.paint(menu, 0xffcccccc);
    f.settle();
    app.clearEvents();
    f.tap(KEY_DOWN);
    CHECK_EQ(app.count(LUMA_KEY, menu), 2);
    CHECK_EQ(app.count(LUMA_KEY, w), 0);
    app.destroy(menu);

    m.kind = LUMA_KIND_TOOLTIP;
    m.flags = 0;
    m.anchor = luma_rect{100, 100, 10, 10};
    uint32_t tip = app.create(m);
    app.paint(tip, 0xff35322d);
    f.settle();
    Rect tr = app.server(tip)->rect;
    CHECK_EQ(f.pixel(tr.x + 10, tr.y + 10), 0x35322d);
    app.clearEvents();
    f.click(tr.x + 10, tr.y + 10);              // goes through to the window below
    Event e;
    bool press = false;
    while (app.take(LUMA_POINTER, &e, w))
        if (e.as<luma_pointer>().kind == LUMA_POINTER_DOWN) press = true;
    CHECK(press);
    CHECK_EQ(app.count(LUMA_POINTER, tip), 0);
    CHECK(f.server->focus == app.server(w));
}

TEST(minimise_zoom_fullscreen)
{
    Fixture f;
    TestClient app(f, "a"), other(f, "b");
    uint32_t back = other.window(100, 100, 0xff0000ff, LUMA_KIND_NORMAL, kAll, 0, 0, 20, 20);
    uint32_t w = app.window(300, 200, 0xffff0000, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    Rect normal = app.wins[w].rect;

    luma_window_state s{};
    s.set = LUMA_STATE_ZOOMED;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.settle();
    CHECK(app.wins[w].state & LUMA_STATE_ZOOMED);
    CHECK(app.wins[w].rect == Rect(0, 0, 640, 480));
    CHECK_EQ(app.wins[w].bufW, 640);            // the client redrew at the new size
    CHECK_EQ(f.pixel(1, 1), 0xff0000);          // no rounded corner, no shadow when zoomed
    CHECK(f.verify());
    s = luma_window_state{};
    s.clear = LUMA_STATE_ZOOMED;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.settle();
    CHECK(app.wins[w].rect == normal);

    s = luma_window_state{};
    s.set = LUMA_STATE_FULLSCREEN;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.settle();
    CHECK(app.wins[w].state & LUMA_STATE_FULLSCREEN);
    CHECK(app.wins[w].rect == Rect(0, 0, 640, 480));
    s = luma_window_state{};
    s.clear = LUMA_STATE_FULLSCREEN;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.settle();
    CHECK(app.wins[w].rect == normal);

    // Minimise: gone from the screen, focus moves on; restore brings both back.
    s = luma_window_state{};
    s.set = LUMA_STATE_MINIMIZED;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.advance(100);
    CHECK(f.server->animating(app.server(w), f.server->now()));
    f.settle();
    CHECK(app.wins[w].state & LUMA_STATE_MINIMIZED);
    CHECK(!(app.wins[w].state & LUMA_STATE_VISIBLE));
    CHECK(f.pixel(250, 200) != 0xff0000);
    CHECK(f.server->focus == other.server(back));
    CHECK(f.verify());
    s = luma_window_state{};
    s.clear = LUMA_STATE_MINIMIZED;
    s.set = LUMA_STATE_FOCUSED;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.settle();
    CHECK_EQ(f.pixel(250, 200), 0xff0000);
    CHECK(f.server->focus == app.server(w));
    CHECK(app.wins[w].state & LUMA_STATE_VISIBLE);

    // Hide and show through the VISIBLE state.
    s = luma_window_state{};
    s.clear = LUMA_STATE_VISIBLE;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.settle();
    CHECK(f.pixel(250, 200) != 0xff0000);
    CHECK(f.server->focus == other.server(back));
    s = luma_window_state{};
    s.set = LUMA_STATE_VISIBLE;
    app.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.settle();
    CHECK_EQ(f.pixel(250, 200), 0xff0000);
    CHECK(f.verify());
}

TEST(move_by_title_bar_and_resize_by_border)
{
    Fixture f;
    TestClient app(f, "a");
    uint32_t w = app.window(300, 200, 0xff00aa00, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    app.clearEvents();
    f.move(150, 110);
    f.press();
    Event e;
    uint32_t serial = 0;
    while (app.take(LUMA_POINTER, &e, w))
        if (e.as<luma_pointer>().kind == LUMA_POINTER_DOWN) serial = e.as<luma_pointer>().serial;
    REQUIRE(serial != 0);
    luma_window_drag d{};
    d.serial = serial;
    app.sendMsg(d, LUMA_WINDOW_DRAG, w);
    f.pump();
    app.clearEvents();
    f.move(200, 150);
    f.move(260, 190);
    CHECK(app.server(w)->rect == Rect(210, 180, 300, 200));
    CHECK_EQ(app.count(LUMA_CONFIGURE, w), 0);  // no event storm while it moves
    f.settle();
    CHECK_EQ(f.pixel(215, 185), 0x00aa00);
    f.release();
    f.settle();
    CHECK(app.wins[w].rect == Rect(210, 180, 300, 200));    // told once, at the end
    CHECK(f.verify());

    // A stale serial does nothing.
    f.move(260, 190);
    f.press();
    d.serial = serial;
    app.sendMsg(d, LUMA_WINDOW_DRAG, w);
    f.pump();
    f.move(300, 220);
    CHECK(app.server(w)->rect == Rect(210, 180, 300, 200));
    f.release();

    // The border outside the window resizes; the right edge here.
    Rect r = app.server(w)->rect;
    f.move(r.right() + 2, r.y + 100);
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_RESIZE_EW);
    f.press();
    CHECK(app.wins[w].state & LUMA_STATE_RESIZING);
    f.move(r.right() + 42, r.y + 100);
    f.settle();
    CHECK_EQ(app.server(w)->rect.w, 340);
    CHECK_EQ(app.wins[w].bufW, 340);
    f.release();
    f.settle();
    CHECK(!(app.wins[w].state & LUMA_STATE_RESIZING));
    // Top-left corner: both edges, the opposite corner stays put.
    r = app.server(w)->rect;
    f.move(r.x - 2, r.y - 2);
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_RESIZE_NWSE);
    f.press();
    f.move(r.x - 32, r.y - 22);
    f.settle();
    Rect n = app.server(w)->rect;
    CHECK_EQ(n.right(), r.right());
    CHECK_EQ(n.bottom(), r.bottom());
    CHECK_EQ(n.w, r.w + 30);
    CHECK_EQ(n.h, r.h + 20);
    f.release();
    f.settle();
    CHECK(f.verify());
}

TEST(resize_shows_old_buffer_without_garbage_and_throttles_configures)
{
    Fixture f;
    TestClient app(f, "a");
    app.autoCommit = false;                     // a client that is slow to redraw
    luma_window_create m{};
    m.kind = LUMA_KIND_NORMAL;
    m.flags = kAll;
    m.rect = luma_rect{100, 100, 200, 150};
    m.min_w = 120;
    m.min_h = 100;
    m.max_w = 400;
    uint32_t w = app.create(m);
    app.paint(w, 0xff3344ff);
    f.settle();
    Rect r = app.server(w)->rect;
    f.move(r.right() + 1, r.bottom() + 1);
    f.press();
    app.clearEvents();
    for (int i = 1; i <= 10; i++) f.move(r.right() + 1 + i * 8, r.bottom() + 1 + i * 5);
    f.settle(100);
    // The frame follows the pointer at once; the old picture is extended to fill it.
    Rect big = app.server(w)->rect;
    CHECK_EQ(big.w, 280);
    CHECK_EQ(big.h, 200);
    CHECK_EQ(f.pixel(big.right() - 3, big.bottom() - 3), 0x3344ff);
    CHECK_EQ(f.pixel(big.right() + 3, big.y + 20) == 0x3344ff, false);
    CHECK(f.verify());
    // One size is sent and then nothing more until the client has drawn it.
    CHECK_EQ(app.count(LUMA_CONFIGURE, w), 1);
    // Smaller than the buffer: clipped.
    for (int i = 10; i >= -6; i--) f.move(r.right() + 1 + i * 8, r.bottom() + 1 + i * 5);
    f.settle(100);
    Rect small = app.server(w)->rect;
    CHECK_EQ(small.w, 152);
    CHECK(f.pixel(small.right() + 4, small.y + 20) != 0x3344ff);
    CHECK(f.verify());
    // Limits hold whatever the pointer does.
    f.move(0, 0);
    CHECK_EQ(app.server(w)->rect.w, 120);
    CHECK_EQ(app.server(w)->rect.h, 100);
    f.move(639, 479);
    CHECK_EQ(app.server(w)->rect.w, 400);
    // When the client catches up, the newest size follows immediately.
    app.paint(w, 0xff3344ff);
    f.pump();
    CHECK(app.count(LUMA_CONFIGURE, w) >= 2);
    CHECK_EQ(app.wins[w].rect.w, 400);
    f.release();
    app.paint(w, 0xff3344ff);
    f.settle();
    CHECK_EQ(app.server(w)->rect.w, 400);
    CHECK(f.verify());
}

TEST(snapping_by_keyboard_and_by_dragging)
{
    Fixture f;
    TestClient app(f, "a");
    uint32_t w = app.window(300, 200, 0xffaa5500, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    Rect normal = app.wins[w].rect;
    f.chord({KEY_LEFTMETA}, KEY_LEFT);
    f.settle();
    CHECK(app.wins[w].state & LUMA_STATE_SNAPPED);
    CHECK(app.wins[w].rect == Rect(0, 0, 320, 480));
    f.chord({KEY_LEFTMETA}, KEY_UP);
    f.settle();
    CHECK(app.wins[w].rect == Rect(0, 0, 320, 240));        // quarter
    f.chord({KEY_LEFTMETA}, KEY_RIGHT);
    f.settle();
    CHECK(app.wins[w].rect == Rect(320, 0, 320, 240));
    f.chord({KEY_LEFTMETA}, KEY_DOWN);
    f.settle();
    CHECK(app.wins[w].rect == Rect(320, 0, 320, 480));      // right half
    f.chord({KEY_LEFTMETA}, KEY_LEFT);
    f.settle();
    CHECK(!(app.wins[w].state & LUMA_STATE_SNAPPED));
    CHECK(app.wins[w].rect == normal);                      // the old size is back
    f.chord({KEY_LEFTMETA}, KEY_UP);
    f.settle();
    CHECK(app.wins[w].state & LUMA_STATE_ZOOMED);
    f.chord({KEY_LEFTMETA}, KEY_DOWN);
    f.settle();
    CHECK(app.wins[w].rect == normal);
    CHECK(f.verify());

    // Dragging to the left edge shows a preview and snaps on release.
    auto startMove = [&](int x, int y) {
        app.clearEvents();
        f.move(x, y);
        f.press();
        Event e;
        uint32_t serial = 0;
        while (app.take(LUMA_POINTER, &e, w))
            if (e.as<luma_pointer>().kind == LUMA_POINTER_DOWN) serial = e.as<luma_pointer>().serial;
        luma_window_drag d{};
        d.serial = serial;
        app.sendMsg(d, LUMA_WINDOW_DRAG, w);
        f.pump();
    };
    startMove(normal.x + 150, normal.y + 10);
    f.move(60, 200);
    CHECK(f.server->snapPreview.empty());
    f.move(0, 200);
    CHECK(f.server->snapPreview == Rect(0, 0, 320, 480));
    f.settle(400);
    uint32_t accentish = f.pixel(160, 440);     // the preview tints the background
    CHECK(accentish != (ws::design::kBackdrop & 0xffffff));
    CHECK(f.verify());
    f.move(0, 20);
    CHECK(f.server->snapPreview == Rect(0, 0, 320, 240));   // corner: a quarter
    f.move(0, 200);
    f.release();
    f.settle();
    CHECK(app.wins[w].rect == Rect(0, 0, 320, 480));
    CHECK(f.server->snapPreview.empty());
    CHECK(f.verify());

    // Dragging it away gives the previous size back, under the pointer.
    startMove(160, 10);
    f.move(165, 12);                            // below the threshold: nothing yet
    CHECK(app.server(w)->state & LUMA_STATE_SNAPPED);
    f.move(300, 150);
    CHECK(!(app.server(w)->state & LUMA_STATE_SNAPPED));
    Rect free = app.server(w)->rect;
    CHECK_EQ(free.w, normal.w);
    CHECK_EQ(free.h, normal.h);
    CHECK(free.contains(300, 150));
    f.release();
    f.settle();
    CHECK_EQ(app.wins[w].rect.w, normal.w);
    // Top edge: zoom.  Escape during a drag puts the window back.
    startMove(app.wins[w].rect.x + 100, app.wins[w].rect.y + 10);
    f.move(320, 0);
    CHECK(f.server->snapPreview == Rect(0, 0, 640, 480));
    f.tap(KEY_ESC);
    CHECK(f.server->drag.mode == ws::Server::Interaction::None);
    CHECK(!(app.server(w)->state & LUMA_STATE_ZOOMED));
    f.release();
    // With the preference off nothing snaps.
    f.setPref("desktop", "snap", "false");
    startMove(app.server(w)->rect.x + 100, app.server(w)->rect.y + 10);
    f.move(0, 200);
    CHECK(f.server->snapPreview.empty());
    f.release();
    f.settle();
    CHECK(!(app.server(w)->state & LUMA_STATE_SNAPPED));
}

TEST(workspaces)
{
    Fixture f;
    TestClient app(f, "a"), shell(f, "luma", 1);
    shell.sendHeader(LUMA_SHELL_SUBSCRIBE);
    uint32_t w1 = app.window(200, 150, 0xffff0000, LUMA_KIND_NORMAL, kAll, 0, 0, 50, 50);
    uint32_t sticky = app.window(100, 100, 0xff00ff00, LUMA_KIND_NORMAL, kAll | LUMA_WF_ALL_WORKSPACES, 0, 0, 400, 300);
    f.click(60, 60);
    shell.clearEvents();
    CHECK_EQ(f.server->workspaceCount, 3);
    f.chord({KEY_LEFTCTRL, KEY_LEFTALT}, KEY_RIGHT);
    CHECK_EQ(f.server->workspace, 1);
    f.advance(100);
    CHECK(f.server->animating(app.server(w1), f.server->now()));    // slides out
    f.settle();
    CHECK(f.pixel(100, 100) != 0xff0000);       // w1 stayed on workspace 0
    CHECK_EQ(f.pixel(450, 350), 0x00ff00);      // the sticky one is everywhere
    CHECK(!(app.wins[w1].state & LUMA_STATE_VISIBLE));
    CHECK(f.server->focus == app.server(sticky));
    Event e;
    REQUIRE(shell.take(LUMA_INFO_WORKSPACE, &e));
    CHECK_EQ(e.as<luma_workspace>().current, 1);
    CHECK_EQ(e.as<luma_workspace>().count, 3);
    CHECK(f.verify());

    // A new window opens on the current workspace.
    uint32_t w2 = app.window(150, 100, 0xff0000ff, LUMA_KIND_NORMAL, kAll, 0, 0, 200, 200);
    CHECK_EQ(app.wins[w2].workspace, 1);
    // Ctrl+Alt+Shift+Left takes the focused window along.
    f.chord({KEY_LEFTCTRL, KEY_LEFTALT, KEY_LEFTSHIFT}, KEY_LEFT);
    f.settle();
    CHECK_EQ(f.server->workspace, 0);
    CHECK_EQ(app.wins[w2].workspace, 0);
    CHECK_EQ(f.pixel(250, 250), 0x0000ff);
    CHECK_EQ(f.pixel(60, 60), 0xff0000);
    // The edges stop.
    f.chord({KEY_LEFTCTRL, KEY_LEFTALT}, KEY_LEFT);
    CHECK_EQ(f.server->workspace, 0);
    // The shell moves windows and switches.
    luma_shell_window sw{};
    sw.action = LUMA_ACT_WORKSPACE;
    sw.value = 2;
    shell.sendMsg(sw, LUMA_SHELL_WINDOW, app.gid(w1));
    f.settle();
    CHECK_EQ(app.wins[w1].workspace, 2);
    CHECK(f.pixel(60, 60) != 0xff0000);
    luma_workspace ws{};
    ws.current = 2;
    shell.sendMsg(ws, LUMA_SHELL_WORKSPACE);
    f.settle();
    CHECK_EQ(f.server->workspace, 2);
    CHECK_EQ(f.pixel(60, 60), 0xff0000);
    // Fewer workspaces: the windows of the removed ones move to the last.
    ws.current = 0;
    ws.count = 2;
    shell.sendMsg(ws, LUMA_SHELL_WORKSPACE);
    f.settle();
    CHECK_EQ(f.server->workspaceCount, 2);
    CHECK_EQ(app.wins[w1].workspace, 1);
    // Activating a window on another workspace goes there.
    sw.action = LUMA_ACT_FOCUS;
    sw.value = 0;
    shell.sendMsg(sw, LUMA_SHELL_WINDOW, app.gid(w1));
    f.settle();
    CHECK_EQ(f.server->workspace, 1);
    CHECK(f.server->focus == app.server(w1));
    CHECK(f.verify());
}

TEST(utility_windows_float_above_their_application)
{
    Fixture f;
    TestClient app(f, "a"), other(f, "b");
    uint32_t main = app.window(300, 200, 0xff101010, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    uint32_t tool = app.window(80, 120, 0xffeeee00, LUMA_KIND_UTILITY, 0, 0, 0, 150, 150);
    uint32_t ow = other.window(200, 200, 0xff0000ff, LUMA_KIND_NORMAL, kAll, 0, 0, 300, 50);
    (void)ow;
    // Clicking the main window raises it, and the palette stays above it.
    f.click(110, 280);
    f.settle();
    CHECK(f.server->focus == app.server(main));
    CHECK_EQ(f.pixel(160, 160), 0xeeee00);
    CHECK_EQ(f.pixel(350, 150), 0x101010);      // above the other application
    auto order = f.server->ordered();
    REQUIRE(order.size() == 3);
    CHECK(order.back() == app.server(tool));
}

TEST(screen_mode_change_keeps_windows_reachable)
{
    Fixture f(800, 600);
    TestClient app(f, "a");
    uint32_t far = app.window(200, 150, 0xffff0000, LUMA_KIND_NORMAL, kAll, 0, 0, 700, 500);
    uint32_t zoomed = app.window(200, 150, 0xff00ff00, LUMA_KIND_NORMAL, kAll, 0, 0, 10, 10);
    luma_window_state s{};
    s.set = LUMA_STATE_ZOOMED;
    app.sendMsg(s, LUMA_WINDOW_STATE, zoomed);
    f.settle();
    CHECK(app.wins[zoomed].rect == Rect(0, 0, 800, 600));
    app.clearEvents();
    f.server->settings.displayW = 400;
    f.server->settings.displayH = 300;
    f.server->applyMode();
    f.settle();
    CHECK_EQ(f.server->screen.w, 400);
    Event e;
    REQUIRE(app.take(LUMA_SCREEN, &e));
    CHECK_EQ(e.as<luma_screen>().width, 400);
    CHECK_EQ(e.as<luma_screen>().work.h, 300);
    CHECK(app.wins[zoomed].rect == Rect(0, 0, 400, 300));
    Rect r = app.wins[far].rect;
    CHECK(r.x <= 400 - ws::design::kMinVisible);
    CHECK(r.y <= 300 - ws::design::kTitleReach);
    CHECK_EQ(f.server->compositor->back().width, 400);
    CHECK(f.verify());
}
