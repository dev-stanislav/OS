// Behaviour of whole applications: quitting, documents, theme changes.
#include "peer.h"

#include <base/prefs.h>

namespace {

Shared* s;

// Two windows; the first asks before it closes.
void asking(Shared* shared)
{
    s = shared;
    Application app("asking", 0, nullptr);
    applyTheme({});
    app.onLaunch = [&app] {
        auto* a = window({200, 100}, WindowStyle::Standard);
        a->setContent<Probe>();
        a->onClose = [a] {
            s->values[0]++;
            if (s->values[0] == 1) return false;            // "Cancel"
            startTimer(20, false, [a] { a->destroy(); });   // the answer comes later
            return false;
        };
        a->show();
        auto* b = window({200, 100}, WindowStyle::Standard);
        b->onClosed = [] { s->closed++; };
        b->show();
        startTimer(50, false, [&app] { app.quit(); });
        startTimer(150, false, [&app] {
            s->values[1] = static_cast<int>(app.windows().size());
            app.quit();
        });
    };
    app.onOpen = [&app](const std::vector<std::string>& files) {
        s->opened += static_cast<int>(files.size());
        snprintf(s->text, sizeof(s->text), "%s", files.empty() ? "" : files.back().c_str());
        (void)app;
    };
    app.onActivate = [] { s->values[2]++; };
    int code = app.run();
    _exit(code ? code : 42);
}

void themed(Shared* shared)
{
    s = shared;
    Application app("themed", 0, nullptr);
    app.onLaunch = [] {
        auto* w = Window::create({.title = "T", .size = {200, 100}, .minSize = {50, 50}, .autosave = "main"});
        w->setContent<Probe>();
        w->show();
        startTimer(10, true, [] { s->values[0] = theme().dark; });
    };
    _exit(app.run());
}

}  // namespace

TEST(quit_waits_for_an_answer)
{
    Peer p(asking);
    p.welcome();
    CHECK(p.wait(LUMA_WINDOW_CREATE));
    uint32_t first = p.window.h.window;
    // Opened again and with files while running.
    char bytes[sizeof(luma_app_open) + 8] = {};
    auto* o = reinterpret_cast<luma_app_open*>(bytes);
    o->h.type = LUMA_OPEN;
    p.raw(bytes, sizeof(luma_app_open));
    memcpy(o->payload, "/a\0/b\0", 6);
    o->length = 1000;                               // more than there is
    p.raw(bytes, sizeof(luma_app_open) + 5);
    p.configure(200, 100);
    EQUAL(p.exitCode(), 42);
    CHECK(first != 0);
    EQUAL(p.shared->values[1], 2);                  // cancelled: both stay
    EQUAL(p.shared->values[0], 2);
    EQUAL(p.shared->closed, 1);
    EQUAL(p.shared->values[2], 1);
    EQUAL(p.shared->opened, 2);
    EQUAL(std::string(p.shared->text), std::string("/b"));
}

TEST(theme_and_geometry_follow_the_preferences)
{
    {
        base::Prefs prefs("appearance");
        prefs.set("mode", "light");
    }
    {
        Peer p(themed);
        p.welcome();
        CHECK(p.wait(LUMA_WINDOW_CREATE));
        p.configure(200, 100);
        CHECK(p.wait(LUMA_COMMIT));
        p.quiet(100);
        EQUAL(p.shared->values[0], 0);
        base::Prefs prefs("appearance");
        prefs.set("mode", "dark");
        CHECK(p.wait(LUMA_COMMIT));
        EQUAL(p.damagedPixels, 200 * 100);
        p.quiet(100);
        EQUAL(p.shared->values[0], 1);
        p.configure(321, 123);
        p.quiet(200);
        p.send(message<luma_header_only>(LUMA_CLOSE, p.window.h.window));
        EQUAL(p.exitCode(), 0);
    }
    Peer p(themed);
    p.welcome();
    CHECK(p.wait(LUMA_WINDOW_CREATE));
    EQUAL(p.window.rect.w, 321);                    // as it was closed
    EQUAL(p.window.rect.h, 123);
    base::Prefs prefs("appearance");
    prefs.remove("mode");
}
