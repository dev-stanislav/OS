// The compositor: damage, occlusion, materials, frame callbacks.
#include <minios.h>
#include <sys/mman.h>
#include <unistd.h>

#include "blit.h"
#include "harness.h"

using namespace wstest;
using ws::Rect;

static const uint32_t kAll = LUMA_WF_RESIZABLE | LUMA_WF_MINIMIZABLE | LUMA_WF_CLOSABLE | LUMA_WF_ZOOMABLE;

namespace {
// A buffer the test keeps mapped, to change pixels and commit damage.
struct Canvas {
    TestClient* c = nullptr;
    uint32_t win = 0, buf = 0;
    uint32_t* px = nullptr;
    int w = 0, h = 0;
    void make(TestClient& client, uint32_t window, bool opaque, uint32_t seed)
    {
        release();
        c = &client;
        win = window;
        w = client.wins[window].rect.w;
        h = client.wins[window].rect.h;
        int fd = -1;
        uint32_t old = client.wins[window].buffer;
        buf = client.buffer(w, h, 0, opaque, &fd);
        px = (uint32_t*)mmap(nullptr, (size_t)w * h * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                // A picture with detail everywhere, translucent in places when allowed.
                uint32_t v = (uint32_t)(x * 7 + y * 13) ^ seed, a = opaque ? 255 : ((x / 16 + y / 16) % 3 ? 255 : 120);
                uint32_t r = (v & 0xff) * a / 255, g = ((v >> 3) & 0xff) * a / 255, b = ((x ^ y) & 0xff) * a / 255;
                px[y * w + x] = a << 24 | r << 16 | g << 8 | b;
            }
        client.commit(window, buf);
        if (old) {
            luma_buffer d{};
            d.buffer = old;
            client.sendMsg(d, LUMA_BUFFER_DESTROY);
        }
    }
    void release()
    {
        if (px) munmap(px, (size_t)w * h * 4);
        px = nullptr;
    }
    bool current() const { return c && c->wins.count(win) && c->wins[win].buffer == buf; }
};

void material(TestClient& c, uint32_t win, Rect r, int radius, uint32_t kind)
{
    char raw[sizeof(luma_window_materials) + sizeof(luma_material)] = {0};
    luma_window_materials* m = (luma_window_materials*)raw;
    m->h = luma_header{LUMA_WINDOW_MATERIALS, 0, win};
    m->count = 1;
    m->items[0] = luma_material{r.luma(), radius, kind};
    c.sendRaw(raw, sizeof(raw));
}

struct Rng {
    uint32_t s;
    uint32_t next() { return s = s * 1664525u + 1013904223u, s >> 8; }
    int range(int lo, int hi) { return lo + (int)(next() % (uint32_t)(hi - lo + 1)); }
};
}  // namespace

TEST(opaque_window_hides_what_is_below)
{
    Fixture f;
    TestClient a(f, "a"), b(f, "b");
    uint32_t below = a.window(100, 100, 0xffff0000, LUMA_KIND_NORMAL, kAll, 0, 0, 200, 200);
    uint32_t above = b.window(300, 300, 0xff0000ff, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    CHECK(!(a.wins[below].state & LUMA_STATE_VISIBLE));  // completely covered
    CHECK(b.wins[above].state & LUMA_STATE_VISIBLE);
    // Frame callbacks only go to windows that can be seen.
    a.commit(below, a.wins[below].buffer, LUMA_COMMIT_FRAME);
    b.commit(above, b.wins[above].buffer, LUMA_COMMIT_FRAME);
    f.settle();
    CHECK_EQ(a.wins[below].frames, 0);
    CHECK_EQ(b.wins[above].frames, 1);
    // Uncover it: now it is told, and the pending callback arrives.
    f.server->setRect(b.server(above), Rect(320, 100, 300, 300), false);
    f.settle();
    CHECK(a.wins[below].state & LUMA_STATE_VISIBLE);
    CHECK_EQ(a.wins[below].frames, 1);
    CHECK_EQ(f.pixel(250, 250), 0xff0000);
    CHECK(f.verify());
    // A minimised window gets none.
    luma_window_state s{};
    s.set = LUMA_STATE_MINIMIZED;
    a.sendMsg(s, LUMA_WINDOW_STATE, below);
    f.settle();
    a.commit(below, a.wins[below].buffer, LUMA_COMMIT_FRAME);
    f.settle();
    CHECK_EQ(a.wins[below].frames, 1);
}

TEST(idle_server_composes_nothing)
{
    Fixture f;
    TestClient a(f, "a");
    a.window(200, 200, 0xff336699);
    f.settle();
    uint64_t frames = f.server->compositor->frames;
    f.advance(2000);                            // two seconds without any change
    CHECK_EQ(f.server->compositor->frames, frames);
    CHECK(!f.server->busy());
    // Nothing is due but the screen saver: the loop sleeps until something happens.
    ws::Nanos due = f.server->nextDeadline();
    CHECK(due == 0 || due > f.server->now() + 60000 * ws::kMs);
    // Moving the pointer repaints two small rectangles, not the screen.
    f.move(10, 10);
    f.settle();
    CHECK_EQ(f.server->compositor->frames, frames);
}

TEST(partial_damage_updates_only_that_part)
{
    Fixture f;
    TestClient a(f, "a");
    uint32_t w = a.window(300, 200, 0xff000000, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    Canvas cv;
    cv.make(a, w, true, 1);
    f.settle();
    CHECK(f.verify());
    for (int i = 0; i < 40 * 40; i++) cv.px[(50 + i / 40) * cv.w + 60 + i % 40] = 0xffffffff;
    Rect d(60, 50, 40, 40);
    a.commit(w, cv.buf, 0, &d);
    f.settle();
    CHECK_EQ(f.pixel(100 + 70, 100 + 60), 0xffffff);
    CHECK_EQ(f.server->compositor->lastArea, 40 * 40);
    CHECK(f.verify());
    cv.release();
}

TEST(opaque_damage_in_translucent_client)
{
    Fixture f;
    TestClient a(f, "a");
    uint32_t win = a.window(300, 200, 0xff000000, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    Canvas canvas;
    canvas.make(a, win, false, 42);
    f.settle();
    Rect d(37, 57, 131, 45);
    for (int y = d.y; y < d.bottom(); ++y)
        for (int x = d.x; x < d.right(); ++x)
            canvas.px[y * canvas.w + x] = 0xff2768a4;
    a.commit(win, canvas.buf, 0, &d);
    f.settle();
    CHECK_EQ(f.pixel(145, 164), 0x2768a4);
    CHECK(f.verify());
    // Hit both a vector lane and a scalar tail on the last copied row.
    for (int i : {101, 130}) {
        canvas.px[(d.bottom() - 1) * canvas.w + d.x + i] = 0x80103020;
        a.commit(win, canvas.buf, 0, &d);
        f.settle();
        CHECK(f.verify());
        canvas.px[(d.bottom() - 1) * canvas.w + d.x + i] = 0xff2768a4;
    }
    a.commit(win, canvas.buf, 0, &d);
    f.settle();
    CHECK(f.verify());
    canvas.release();
}

TEST(blur_and_window_scaling_preserve_clipped_sample_positions)
{
    uint32_t cells[7 * 5];
    Rng rng{123};
    for (auto& cell : cells) cell = rng.next();   // opaque source, undefined alpha
    auto reference = [&](int u, int v) {
        u = ws::clampv(u, 0, 6 << 16);
        v = ws::clampv(v, 0, 4 << 16);
        int x = u >> 16, y = v >> 16;
        auto horizontal = [&](int row) {
            const auto* p = cells + 7 * row;
            return ws::mixPx(p[x], p[x < 6 ? x + 1 : x], (u >> 8) & 255);
        };
        return ws::mixPx(horizontal(y), horizontal(y < 4 ? y + 1 : y), (v >> 8) & 255) | 0xff000000u;
    };
    for (int f : {1, 2, 3, 4, 8}) {
        Rect at(-1, 2, 7 * f, 5 * f), clip(1, 1, 7 * f - 2, 5 * f + 3);
        auto glass = ws::makeSurface(7 * f, 5 * f + 4, true);
        auto window = ws::makeSurface(7 * f, 5 * f + 4, true);
        REQUIRE(glass.pixels && window.pixels);
        ws::upscaleCells(glass, at, clip, cells, 7, 5, f);
        ws::drawScaled(window, clip, at, {cells, 7, 5, 7, true}, 7, 5, 255, 0);
        int step = 65536 / f, first = step / 2 - 32768;
        for (int y = 0; y < glass.height; ++y)
            for (int x = 0; x < glass.width; ++x) {
                uint32_t want = clip.contains(x, y) && at.contains(x, y)
                                    ? reference((x - at.x) * step + first, (y - at.y) * step + first) : 0;
                CHECK_EQ(ws::rowOf(glass, y)[x], want);
                CHECK_EQ(ws::rowOf(window, y)[x], want);
            }
        ws::freeSurface(window);
        ws::freeSurface(glass);
    }
}

TEST(material_is_blurred_tinted_and_cached)
{
    Fixture f;
    TestClient shell(f, "luma", 1), a(f, "a");
    uint32_t desk = shell.window(640, 480, 0xff000000, LUMA_KIND_DESKTOP, 0, 0, 0, 0, 0);
    Canvas wall;
    wall.make(shell, desk, true, 0x5555);
    // A translucent panel over the patterned wallpaper.
    uint32_t panel = a.window(300, 200, 0, LUMA_KIND_NORMAL, kAll, 0, 0, 100, 100);
    a.paint(panel, 0x00000000, false);
    material(a, panel, Rect(0, 0, 300, 200), 0, LUMA_MATERIAL_MENU);
    f.settle();
    CHECK(f.verify());
    // Blur: neighbours are nearly equal although the wallpaper below is busy.
    uint32_t p0 = f.pixel(250, 200), p1 = f.pixel(251, 200), p2 = f.pixel(250, 201);
    auto dist = [](uint32_t x, uint32_t y) {
        return abs((int)(x >> 16 & 255) - (int)(y >> 16 & 255)) + abs((int)(x >> 8 & 255) - (int)(y >> 8 & 255)) +
               abs((int)(x & 255) - (int)(y & 255));
    };
    CHECK(dist(p0, p1) <= 6);
    CHECK(dist(p0, p2) <= 6);
    int rough = 0, smooth = 0;
    for (int x = 0; x < 20; x++) {
        rough += dist(f.pixel(20 + x, 30), f.pixel(21 + x, 30));        // the wallpaper itself
        smooth += dist(f.pixel(240 + x, 200), f.pixel(241 + x, 200));   // through the material
    }
    CHECK(rough > 100);
    CHECK(smooth < rough / 4);
    // Tint: close to the light "menu" colour, #FBFAF8 at 88 %.
    CHECK((p0 >> 16 & 255) > 200 && (p0 & 255) > 190);

    // The window's own commits reuse the cached backdrop.
    uint64_t updates = f.server->compositor->blurUpdates;
    a.paint(panel, 0x40200000, false);
    f.settle();
    CHECK_EQ(f.server->compositor->blurUpdates, updates);
    CHECK(f.verify());
    // A change of the wallpaper under it is blurred again, and only around the change.
    for (int i = 0; i < 20 * 20; i++) wall.px[(180 + i / 20) * wall.w + 200 + i % 20] = 0xff00ff00;
    Rect d(200, 180, 20, 20);
    shell.commit(desk, wall.buf, 0, &d);
    f.settle();
    CHECK(f.server->compositor->blurUpdates > updates);
    CHECK(f.server->compositor->lastArea < 300 * 200);
    CHECK(f.verify());
    // A change elsewhere does not touch the cache.
    updates = f.server->compositor->blurUpdates;
    for (int i = 0; i < 20 * 20; i++) wall.px[(400 + i / 20) * wall.w + 500 + i % 20] = 0xff00ff00;
    Rect far(500, 400, 20, 20);
    shell.commit(desk, wall.buf, 0, &far);
    f.settle();
    CHECK_EQ(f.server->compositor->blurUpdates, updates);
    CHECK(f.verify());

    // Transparency off: the opaque colour of DESIGN.md, exactly.
    f.setPref("appearance", "reduce_transparency", "true");
    a.paint(panel, 0x00000000, false);
    f.settle();
    CHECK_EQ(f.pixel(250, 200), 0xfbfaf8);
    CHECK(f.verify());
    f.setPref("appearance", "reduce_transparency", "false");
    f.setPref("appearance", "mode", "dark");
    f.settle();
    uint32_t darkPx = f.pixel(250, 200);
    CHECK((darkPx >> 16 & 255) < 110);          // dark tint #33312E at 86 %
    CHECK(f.verify());
    // "performance" draws no blur at all.
    f.setPref("appearance", "effects", "performance");
    f.settle();
    CHECK_EQ(f.pixel(250, 200), 0x33312e);
    CHECK(f.verify());
    wall.release();
}

TEST(scaled_and_faded_windows_compose_correctly)
{
    Fixture f;
    TestClient a(f, "a");
    uint32_t w = a.window(200, 150, 0xffffffff, LUMA_KIND_NORMAL, kAll, 0, 12, 100, 100);
    uint32_t bg = ws::design::kBackdrop & 0xffffff;
    // Half way through the minimise animation the window is smaller and still there.
    luma_window_state s{};
    s.set = LUMA_STATE_MINIMIZED;
    a.sendMsg(s, LUMA_WINDOW_STATE, w);
    f.advance(120);
    ws::Present p = f.server->presentation(a.server(w), f.server->now());
    CHECK(p.r.w < 190 && p.r.w > 20);
    Rect r = p.r.round();
    uint32_t mid = f.pixel(r.x + r.w / 2, r.y + r.h / 2);
    CHECK(mid != bg);
    CHECK(f.verify());                          // also in the middle of an animation
    f.settle();
    CHECK_EQ(f.pixel(200, 175), bg);
    CHECK(f.verify());
}

TEST(damage_incremental_equals_full_recomposition)
{
    for (uint32_t seed = 1; seed <= 3 && !failures; seed++) {
        Fixture f(480, 360);
        Rng rng{seed * 7919};
        TestClient shell(f, "luma", 1);
        TestClient apps[3] = {TestClient(f, "a"), TestClient(f, "b"), TestClient(f, "c")};
        std::vector<Canvas> canvases;
        auto add = [&](TestClient& c, uint32_t win, bool opaque) {
            Canvas cv;
            cv.make(c, win, opaque, rng.next());
            canvases.push_back(cv);
        };
        uint32_t desk = shell.window(480, 360, 0xff000000, LUMA_KIND_DESKTOP, 0, 0, 0, 0, 0);
        add(shell, desk, true);
        uint32_t panel = shell.window(480, 24, 0x00000000, LUMA_KIND_PANEL, LUMA_WF_NO_FOCUS, 0, 0, 0, 0);
        add(shell, panel, false);
        material(shell, panel, Rect(0, 0, 480, 24), 0, LUMA_MATERIAL_PANEL);
        uint32_t dock = shell.window(200, 48, 0, LUMA_KIND_DOCK, LUMA_WF_NO_FOCUS, 0, 16, 140, 304);
        add(shell, dock, false);
        material(shell, dock, Rect(0, 0, 200, 48), 16, LUMA_MATERIAL_DOCK);
        f.settle();

        struct Win {
            TestClient* c;
            uint32_t id;
        };
        std::vector<Win> wins;
        const char* opName = "";
        for (int step = 0; step < 220 && !failures; step++) {
            int op = rng.range(0, 12);
            Win* any = wins.empty() ? nullptr : &wins[(size_t)rng.range(0, (int)wins.size() - 1)];
            ws::Window* sw = any ? any->c->server(any->id) : nullptr;
            switch (op) {
            case 0:
            case 1: {
                opName = "create";
                if (wins.size() >= 7) break;
                TestClient& c = apps[rng.range(0, 2)];
                bool opaque = rng.range(0, 3) != 0;
                int ww = rng.range(60, 260), hh = rng.range(50, 200);
                uint32_t id = c.window(ww, hh, 0xff202020, rng.range(0, 5) ? LUMA_KIND_NORMAL : LUMA_KIND_UTILITY,
                                       kAll | (rng.range(0, 6) ? 0 : LUMA_WF_NO_SHADOW), 0,
                                       rng.range(0, 2) ? 12 : 0, rng.range(-40, 400), rng.range(0, 300));
                add(c, id, opaque);
                if (!opaque || rng.range(0, 2) == 0)
                    material(c, id, Rect(0, 0, rng.range(20, ww), hh), rng.range(0, 1) ? 0 : 8,
                             (uint32_t)rng.range(LUMA_MATERIAL_SIDEBAR, LUMA_MATERIAL_HUD));
                wins.push_back({&c, id});
                break;
            }
            case 2: {
                opName = "destroy";
                if (!any) break;
                any->c->destroy(any->id);
                wins.erase(wins.begin() + (any - wins.data()));
                break;
            }
            case 3:
            case 4: {
                opName = "repaint part";
                Canvas& cv = canvases[(size_t)rng.range(0, (int)canvases.size() - 1)];
                if (!cv.current()) break;
                Rect d(rng.range(0, cv.w - 1), rng.range(0, cv.h - 1), rng.range(1, 80), rng.range(1, 60));
                d = d.intersect(Rect(0, 0, cv.w, cv.h));
                uint32_t color = 0xff000000 | rng.next();
                for (int y = d.y; y < d.bottom(); y++)
                    for (int x = d.x; x < d.right(); x++) cv.px[y * cv.w + x] = color;
                cv.c->commit(cv.win, cv.buf, 0, &d);
                break;
            }
            case 5: {
                opName = "move";
                if (!sw) break;
                f.server->setRect(sw, sw->rect.moved(rng.range(-60, 60), rng.range(-40, 40)), rng.range(0, 3) == 0);
                break;
            }
            case 6: {
                opName = "activate";
                if (sw) f.server->activate(sw);
                break;
            }
            case 7: {
                opName = "minimise or restore";
                if (sw) f.server->setMinimized(sw, !(sw->state & LUMA_STATE_MINIMIZED));
                break;
            }
            case 8: {
                opName = "zoom or snap";
                if (!sw || sw->kind != LUMA_KIND_NORMAL) break;
                if (rng.range(0, 1)) f.server->setZoomed(sw, !(sw->state & LUMA_STATE_ZOOMED));
                else f.server->setSnap(sw, (ws::Snap)rng.range(0, 6));
                break;
            }
            case 9: {
                opName = "pointer";
                f.server->inputPosition(rng.range(0, 479), rng.range(0, 359));
                if (rng.range(0, 3) == 0) {
                    f.server->inputButton(1, true);
                    f.pump();
                    f.server->inputButton(1, false);
                }
                break;
            }
            case 10: {
                opName = "popup";
                if (!any || !sw || !sw->mapped) break;
                luma_window_create m{};
                m.kind = LUMA_KIND_POPUP;
                m.parent = any->id;
                m.rect = luma_rect{0, 0, rng.range(40, 160), rng.range(30, 140)};
                m.anchor = luma_rect{rng.range(0, 100), rng.range(0, 100), 10, 10};
                m.side = (uint32_t)rng.range(0, 3);
                m.radius = 10;
                uint32_t id = any->c->create(m);
                any->c->paint(id, 0x80404040, false);
                material(*any->c, id, Rect(0, 0, m.rect.w, m.rect.h), 10, LUMA_MATERIAL_MENU);
                wins.push_back({any->c, id});
                break;
            }
            case 11: {
                opName = "workspace";
                f.server->setWorkspace((uint32_t)rng.range(0, 2));
                break;
            }
            case 12: {
                opName = "overview or desktop";
                f.server->setOverview((uint32_t)rng.range(0, 3));
                break;
            }
            }
            // Popups the server dismissed are simply forgotten by this test.
            if (rng.range(0, 2) == 0) f.advance(rng.range(4, 90));
            else f.settle();
            for (Canvas& cv : canvases)
                if (!cv.current() && cv.c->wins.count(cv.win) && rng.range(0, 1)) cv.make(*cv.c, cv.win, true, rng.next());
            if (!f.verify()) {
                char text[128];
                snprintf(text, sizeof(text), "seed %u, step %d, after \"%s\"", seed, step, opName);
                failAt(__FILE__, __LINE__, text);
            }
            for (TestClient& c : apps) CHECK(!c.disconnected);
            CHECK(!shell.disconnected);
        }
        for (Canvas& cv : canvases) cv.release();
    }
}
