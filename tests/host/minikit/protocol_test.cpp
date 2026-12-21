// Exact messages, broken messages, a lost connection.
#include <minikit/shell.h>

#include "peer.h"

namespace {

// The application of these tests.
void clientMain(Shared* shared, bool shell)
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
    app.setMenus({MenuItem("Test", {MenuItem("Count", [&app] {
                                                    app.windows()[0]->setTitle("Count " + std::to_string(++s->menuActions));
                                                }, "Ctrl+K"),
                                    MenuItem("Off", [] { s->menuActions += 100; }).enableIf([] { return false; })})});
    if (shell) shell::subscribe();
    int code = app.run();
    rusage u;
    getrusage(RUSAGE_SELF, &u);
    s->cpu = static_cast<double>(u.ru_utime.tv_sec) * 1000 + static_cast<double>(u.ru_utime.tv_usec) / 1000;
    if (code) _exit(code);
}
void client(Shared* s) { clientMain(s, false); }
void shellClient(Shared* s) { clientMain(s, true); }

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
    // Shortcuts in one batch; the menu bar still learns about the last title.
    auto key = message<luma_key>(LUMA_KEY, p.window.h.window);
    key.code = KEY_K, key.base = 'k', key.mods = LUMA_MOD_CTRL, key.down = 1;
    p.send(key);
    p.send(key);
    p.quiet(200);
    EQUAL(p.shared->menuActions, 3);
    CHECK(p.menu.find("Count 3\n") != std::string::npos);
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
    Peer p(shellClient);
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
