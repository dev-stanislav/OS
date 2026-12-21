// The interface for the desktop shell, and data that travels through the server.
#include <minikit/shell.h>

#include "peer.h"

namespace {

Shared* s;

void shellClient(Shared* shared)
{
    s = shared;
    Application app("dock", 0, nullptr);
    applyTheme({});
    app.onLaunch = [] {
        auto* w = shell::createSurface(LUMA_KIND_DOCK, {400, 740, 480, 60}, "Dock");
        w->setContent<Probe>(Size{480, 60});
        shell::setMaterials(w, {{{0, 0, 480, 60}, 16, LUMA_MATERIAL_DOCK}});
        w->show();
        shell::reserveEdge(w, LUMA_EDGE_BOTTOM, 64);
        shell::subscribe();
        shell::setHotkey("Super+Space", [](bool down) { s->values[0] += down ? 1 : 10; });
        shell::onWindowsChanged = [] { s->values[1]++; s->values[2] = static_cast<int>(shell::windows().size()); };
        shell::onAppsChanged = [] { s->values[3] = shell::activeApp() ? shell::activeApp()->pid : -1; };
        shell::onMenusChanged = [](uint32_t client) {
            std::vector<MenuItem> menus = shell::appMenus(client);
            std::string out;
            auto walk = [&](auto& self, const std::vector<MenuItem>& items) -> void {
                for (const MenuItem& i : items) {
                    out += i.separator ? "-" : i.title;
                    if (!i.enabled) out += "*";
                    if (i.checked) out += "+";
                    if (i.shortcut) out += "[" + i.shortcut.display() + "]";
                    if (!i.submenu.empty()) out += "(", self(self, i.submenu), out += ")";
                    out += " ";
                }
            };
            walk(walk, menus);
            snprintf(s->text, sizeof(s->text), "%s", out.c_str());
            if (!menus.empty() && !menus[0].submenu.empty() && menus[0].submenu[0].action) menus[0].submenu[0].action();
        };
        shell::capture(0, {}, true, [](Image i) { s->values[4] = i.width() * 1000 + i.height(); s->pixels[0] = testing::pixelAt(i, 1, 1); });
        shell::capture(0, {}, true, [](Image i) { s->values[5] = i ? 1 : -1; });
    };
    _exit(app.run());
}

void dataClient(Shared* shared)
{
    s = shared;
    Application app("example", 0, nullptr);
    applyTheme({});
    struct Target : Probe {
        int dragOver(const DragEvent& e) override { s->values[0]++; return e.data->has("text/plain") ? DropCopy : DropNone; }
        int dropped(const DragEvent& e) override { snprintf(s->text, sizeof(s->text), "%s", e.data->get("text/plain")->c_str()); return DropCopy; }
        void mouseDrag(const MouseEvent&) override
        {
            if (s->values[1]++ == 0)
                startDrag(DataBundle::text("dragged"), Image(gfx_surface_create(16, 16)), {4, 4}, DropCopy, [](int action) { s->values[2] = 100 + action; });
        }
    };
    app.onLaunch = [] {
        auto* w = window({200, 100});
        w->setContent<Target>();
        w->show();
        clipboard::onChange = [] {
            clipboard::getText([](std::string t) { snprintf(s->title, sizeof(s->title), "%s", t.c_str()); });
            clipboard::get("image/png", [](std::string t) { s->values[3] = 1 + static_cast<int>(t.size()); });
        };
        clipboard::setText("mine");
    };
    _exit(app.run());
}

luma_data bundle(uint16_t type, uint32_t window, const char* mime, uint32_t offset, uint32_t size)
{
    auto d = message<luma_data>(type, window);
    d.count = 1;
    d.actions = LUMA_DROP_COPY;
    d.x = d.y = 50;
    copyText(d.formats[0].mime, mime);
    d.formats[0].offset = offset;
    d.formats[0].size = size;
    return d;
}

}  // namespace

TEST(shell_interface)
{
    Peer p(shellClient);
    p.welcome();
    CHECK(p.wait(LUMA_WINDOW_CREATE));
    EQUAL(p.window.kind, static_cast<uint32_t>(LUMA_KIND_DOCK));
    EQUAL(p.window.rect.x, 400);
    EQUAL(p.window.rect.y, 740);
    CHECK(p.window.flags & LUMA_WF_NO_FOCUS);
    CHECK(p.wait(LUMA_WINDOW_MATERIALS));
    EQUAL(p.as<luma_window_materials>().count, 1u);
    CHECK(p.wait(LUMA_SHELL_RESERVE));
    EQUAL(p.as<luma_shell_reserve>().size, 64);
    CHECK(p.wait(LUMA_SHELL_SUBSCRIBE));
    CHECK(p.wait(LUMA_SHELL_HOTKEY));
    auto key = p.as<luma_shell_hotkey>();
    EQUAL(key.code, static_cast<uint32_t>(KEY_SPACE));
    EQUAL(key.mods, static_cast<uint32_t>(LUMA_MOD_SUPER));
    CHECK(p.wait(LUMA_SHELL_CAPTURE));
    CHECK(p.wait(LUMA_SHELL_CAPTURE));
    key.h.type = LUMA_HOTKEY;
    for (uint32_t down : {1u, 0u}) key.down = down, p.send(key);
    for (uint32_t i = 0; i < 20; i++) {
        auto w = message<luma_info_window>(LUMA_INFO_WINDOW, 100 + i % 10);
        w.order = 20 - i;
        p.send(w);
    }
    auto app = message<luma_info_app>(LUMA_INFO_APP, 7);
    app.pid = 70, app.active = 1;
    p.send(app);
    app.h.window = 8, app.pid = 80;
    p.send(app);
    p.quiet(200);
    EQUAL(p.shared->values[0], 11);
    EQUAL(p.shared->values[2], 10);
    CHECK(p.shared->values[1] <= 10);               // bursts are told once
    EQUAL(p.shared->values[3], 80);

    std::string menu = "0\t0\ts\t\t\tFile\n1\t5\t\tCtrl+S\t\tSave\n1\t0\t-\t\t\t\n1\t0\ts\t\t\tMore\n2\t6\tc\t\t\tDeep\n"
                       "7\t9\t\t\t\tToo deep\nnonsense\n1\t8\td\t\t\tOff\tx\n0\t0\ts\t\t\tEdit";
    std::vector<char> m(sizeof(luma_info_menu) + menu.size());
    auto* info = reinterpret_cast<luma_info_menu*>(m.data());
    info->h.type = LUMA_INFO_MENU;
    info->h.window = 8;
    info->length = 0xffffffff;                      // longer than the message
    memcpy(info->text, menu.data(), menu.size());
    p.raw(m.data(), m.size());
    CHECK(p.wait(LUMA_SHELL_MENU_ACTION));
    EQUAL(p.as<luma_shell_menu_action>().item, 5u);
    EQUAL(p.as<luma_shell_menu_action>().h.window, 8u);
    EQUAL(std::string(p.shared->text), std::string("File(Save[Ctrl+S] - More(Deep+ ) Off\tx* ) Edit "));

    auto c = message<luma_captured>(LUMA_CAPTURED);
    c.width = 20, c.height = 10;
    std::string pixels(20 * 10 * 4, '\x80');
    p.sendMemory(c, pixels);
    c.width = 16000, c.height = 16000;              // more than the memory holds
    p.sendMemory(c, pixels);
    p.quiet(200);
    EQUAL(p.shared->values[4], 20010);
    EQUAL(p.shared->pixels[0], 0x80808080u);
    EQUAL(p.shared->values[5], -1);
    p.send(message<luma_header_only>(LUMA_QUIT));
    EQUAL(p.exitCode(), 0);
}

TEST(clipboard_and_drops_through_the_server)
{
    Peer p(dataClient);
    p.welcome();
    CHECK(p.wait(LUMA_CLIPBOARD_SET));
    auto set = p.as<luma_data>();
    EQUAL(set.count, 1u);
    EQUAL(set.formats[0].size, 4u);
    char text[5] = {};
    CHECK(pread(p.memory, text, 4, 0) == 4);
    EQUAL(std::string(text), std::string("mine"));
    p.configure(200, 100);
    p.send(bundle(LUMA_CLIPBOARD_CHANGED, 0, "text/plain", 0, 5));
    CHECK(p.wait(LUMA_CLIPBOARD_GET));
    EQUAL(std::string(p.as<luma_clipboard_get>().mime), std::string("text/plain"));
    p.sendMemory(bundle(LUMA_CLIPBOARD_DATA, 0, "text/plain", 1, 5), "xhello!");
    p.quiet(100);
    EQUAL(std::string(p.shared->title), std::string("hello"));
    EQUAL(p.shared->values[3], 1);                  // not there: answered without a request
    // Offsets outside of the memory give nothing.
    p.send(bundle(LUMA_CLIPBOARD_CHANGED, 0, "text/plain", 0, 5));
    CHECK(p.wait(LUMA_CLIPBOARD_GET));
    p.sendMemory(bundle(LUMA_CLIPBOARD_DATA, 0, "text/plain", 0xfffffff0u, 0x20), "hello");
    p.quiet(100);
    EQUAL(std::string(p.shared->title), std::string(""));

    uint32_t id = p.window.h.window;
    p.send(bundle(LUMA_DRAG_ENTER, id, "text/plain", 0, 5));
    CHECK(p.wait(LUMA_DRAG_STATUS));
    EQUAL(p.as<luma_value>().value, static_cast<uint32_t>(LUMA_DROP_COPY));
    p.sendMemory(bundle(LUMA_DRAG_DROP, id, "text/plain", 0, 5), "apple");
    CHECK(p.wait(LUMA_DRAG_FINISH));
    EQUAL(p.as<luma_value>().value, static_cast<uint32_t>(LUMA_DROP_COPY));
    EQUAL(std::string(p.shared->text), std::string("apple"));

    p.pointer(LUMA_POINTER_DOWN, 20, 20, 1);
    p.pointer(LUMA_POINTER_MOVE, 40, 40);
    CHECK(p.wait(LUMA_DRAG_START));
    auto start = p.as<luma_data>();
    CHECK(start.icon != 0);
    EQUAL(start.icon_x, 4);
    auto ended = message<luma_value>(LUMA_DRAG_ENDED, id);
    ended.value = LUMA_DROP_COPY;
    p.send(ended);
    p.quiet(100);
    EQUAL(p.shared->values[2], 100 + static_cast<int>(DropCopy));
    p.send(message<luma_header_only>(LUMA_QUIT));
    EQUAL(p.exitCode(), 0);
}
