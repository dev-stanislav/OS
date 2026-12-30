#include <minikit/minikit.h>
#include <pcbridge/apps.h>
#include <pcbridge/link.h>
#include "desktop.h"

namespace
{
using namespace mk;
using namespace pcbridge;
using std::string;

struct Style {
    const char* icon;
    const char* detail;
    Color color, shade;
};

constexpr Style styles[] = {
    {"symbols/message", "Messenger", 0xff54c7fb, 0xff177bdc},
    {"symbols/terminal", "Interactive terminal", 0xff3f5467, 0xff101c28},
    {"symbols/game", "Games and library", 0xff5873d3, 0xff232392},
    {"symbols/code", "Code editor", 0xff2abebf, 0xff127991},
    {"symbols/globe", "Web browser", 0xffff975c, 0xffe04373},
    {"symbols/display", "Web browser", 0xff42c78d, 0xff1973c9},
};
static_assert(sizeof(styles) / sizeof(*styles) == count);

class Tile final : public View
{
public:
    Tile(unsigned index, std::function<void()> open) : index(index), open(std::move(open))
    {
        focusable = true;
    }

    void update(const Reply& state)
    {
        offline = state.status == Status::Offline;
        found = state.installed(index);
        setEnabled(found && !state.readOnly);
        tooltip = string(clients[index].title) + "  ·  " + (enabled() ? tr("Open in Windows") :
                  tr(message(offline ? Status::Offline : found ? Status::ReadOnly : Status::Missing)));
        invalidate();
    }

    void paint(Painter& p) override
    {
        const auto& t = theme();
        const auto& style = styles[index];
        Rect r = bounds();
        float cy = r.h / 2;
        bool hot = enabled() && hovered();
        p.shadow(r, 16, 5, 2, t.dark ? 0x28000000 : 0x0922467a);
        p.fill(r, 16, pressed ? t.controlPressed : hot ? t.controlHover : t.card);
        p.stroke(r, 16, 1, hot ? t.accent : t.separator);
        Rect icon{16, cy - 23, 46, 46};
        if (found) p.gradient(icon, 13, style.color, style.shade);
        else p.fill(icon, 13, t.controlDisabled);
        p.icon(style.icon, {26, cy - 13, 26, 26}, found ? 0xffffffff : t.textSecondary);
        p.text(clients[index].title, {76, cy - 23, r.w - 112, 24}, {16, Weight::SemiBold},
               found ? t.text : t.textSecondary);
        p.text(tr(found ? style.detail : offline ? "Offline" : "Not found"),
               {76, cy + 2, r.w - 89, 20}, {13}, t.textSecondary);
        if (enabled())
            p.icon("symbols/arrow-up-right", {r.w - 31, cy - 12, 18, 18}, hot ? t.accentText : t.textSecondary);
        if (focusRingVisible()) p.focusRing(r, 16);
    }

    bool mouseDown(const MouseEvent& e) override
    {
        pressed = enabled() && e.button == 1;
        invalidate();
        return pressed;
    }
    void mouseUp(const MouseEvent& e) override
    {
        bool activate = pressed && enabled() && bounds().contains(e.pos);
        pressed = false;
        invalidate();
        if (activate) open();
    }
    bool keyDown(const KeyEvent& e) override
    {
        if (!enabled() || (!e.is(KEY_ENTER) && !e.is(KEY_SPACE))) return false;
        open();
        return true;
    }
    void mouseEnter() override { invalidate(); }
    void mouseLeave() override { invalidate(); }

private:
    unsigned index;
    std::function<void()> open;
    bool pressed = false, found = false, offline = true;
};

class Library final : public View
{
public:
    Library(Window* host, Reply initial, int selected)
    {
        for (unsigned i = 0; i < count; ++i) {
            tiles[i] = add<Tile>(i, [this, i] { set(request(Action::Open, i), i); });
        }
        refresh = add<Button>(tr("Refresh"), [this] { reload(); });
        refresh->setIcon("symbols/refresh");
        exe = add<Button>(tr("Open EXE library"), [] { base::launchApp("winexe"); }, ButtonStyle::Link);
        base::AppInfo browser;
        if (Endpoint(Helper::Video).port && base::findApp("browser", &browser)) {
            telegram = add<Button>("Telegram Web", [] {
                base::launchApp("browser", {"https://web.telegram.org/k/"});
            });
            steam = add<Button>(tr("Steam Store"), [] {
                base::launchApp("browser", {"https://store.steampowered.com/"});
            });
        }
        base::AppInfo terminal;
        if (Endpoint(Helper::Desktop).port)
            desktop = add<Button>("Telegram Desktop", [] { base::launchApp("pcapps", {"--linux=telegram"}); });
        if (Endpoint(Helper::Steam).port)
            library = add<Button>("Steam", [] { base::launchApp("pcapps", {"--linux=steam"}); });
        if (Endpoint(Helper::Wine).port)
            wine = add<Button>("Wine", [] { base::launchApp("pcapps", {"--linux=wine"}); });
        if (Endpoint(Helper::Codex).port && base::findApp("terminal", &terminal))
            codex = add<Button>("Codex CLI", [] { base::launchApp("terminal", {"--command=codex"}); });
        host->addShortcut("Ctrl+R", [this] { reload(); });
        set(initial, selected);
    }

    void reload() { set(request(), -1); }

    void arrange() override
    {
        auto r = bounds();
        refresh->setFrame({r.w - 147, 32, 123, 32});
        exe->setFrame({r.w - 178, r.h - 42, 163, 32});
        float width = (r.w - 58) / 2;
        float height = (r.h - (telegram || codex || desktop || library || wine ? 232 : 180)) / 3;
        float right = r.w - 22;
        auto place = [&](Button* b, float w) {
            if (!b) return;
            b->setFrame({right - w, r.h - 96, w, 32});
            right -= w + 8;
        };
        place(wine, 68);
        place(codex, 100);
        place(steam, 132);
        place(library, 82);
        place(telegram, 126);
        place(desktop, 148);
        labelWidth = right - 68;
        for (unsigned i = 0; i < count; ++i)
            tiles[i]->setFrame({22 + (i % 2) * (width + 14), 100 + (i / 2) * (height + 12), width, height});
    }

    void paint(Painter& p) override
    {
        const auto& t = theme();
        auto r = bounds();
        p.fill(r, t.dark ? t.window : 0xfff4f7fb);
        p.gradient({0, 0, r.w, 96}, 0, t.dark ? 0xff202e44 : 0xffe0f0fe, t.dark ? t.window : 0xfff4f7fb);
        p.icon("apps/pcapps", {17, 13, 70, 70});
        p.text(tr("Open in Windows"), {99, 16, r.w - 260, 32}, {22, Weight::Bold}, t.text);
        p.textBox(tr("Installed apps open in a separate window on this computer."),
                  {100, 49, r.w - 260, 43}, {13}, t.textSecondary);
        if (telegram || codex || desktop || library || wine) {
            p.icon(telegram ? "apps/browser" : wine ? "apps/winexe" : "apps/terminal", {24, r.h - 98, 36, 36});
            p.text(labelWidth < 145 ? "MiniOS" : tr("Open in MiniOS"), {68, r.h - 95, labelWidth, 30},
                   {14, Weight::SemiBold}, t.text);
        }
        p.hline(23, r.h - 51, r.w - 46, t.separator);
        p.circle({30, r.h - 25}, 4, light);
        Font font{12, Weight::Medium};
        float height = std::min(40.f, textSize(note, font, r.w - 222).h);
        p.textBox(note, {44, r.h - 25 - height / 2, r.w - 222, height + 1}, font, t.textSecondary);
    }

private:
    Tile* tiles[count]{};
    Button *refresh, *exe;
    Button *telegram = nullptr, *steam = nullptr, *codex = nullptr, *desktop = nullptr;
    Button *library = nullptr, *wine = nullptr;
    float labelWidth = 0;
    string note;
    Color light = 0;
    void set(const Reply& state, int selected)
    {
        for (auto* t : tiles) t->update(state);
        auto status = state.status;
        if (status == Status::Ready && state.readOnly) status = Status::ReadOnly;
        light = status == Status::Ready || status == Status::Started ? theme().success :
                status == Status::ReadOnly ? theme().info : theme().warning;
        note = selected >= 0 ? string(clients[selected].title) + "  ·  " : "";
        note += tr(message(status));
        invalidate();
    }
};
}

int main(int argc, char** argv)
{
    using namespace pcbridge;
    using namespace mk;
    if (argc == 2 && string(argv[1]) == "--linux=telegram") return linuxDesktop(argc, argv, DesktopApp::Telegram);
    if (argc == 2 && string(argv[1]) == "--linux=steam") return linuxDesktop(argc, argv, DesktopApp::Steam);
    if ((argc == 2 || argc == 3) && string(argv[1]) == "--linux=wine")
        return linuxDesktop(argc, argv, DesktopApp::Wine);
    int target = -1;
    if (argc == 2 && base::startsWith(argv[1], "--open=")) target = find(argv[1] + 7);
    Reply result = target < 0 ? request() : request(Action::Open, target);
    if (result.status == Status::Started) return 0;
    Application app("pcapps", argc, argv);
    app.onLaunch = [&] {
        auto area = app.workArea();
        bool desktop = Endpoint(Helper::Desktop).port;
        bool steam = Endpoint(Helper::Steam).port;
        bool wine = Endpoint(Helper::Wine).port;
        bool extra = desktop || steam || wine || Endpoint(Helper::Video).port || Endpoint(Helper::Codex).port;
        float width = steam && desktop ? 844.f : desktop || steam ? 784.f : 722.f;
        float minimum = steam && desktop ? 784.f : desktop || steam ? 710.f : extra ? 656.f : 610.f;
        if (wine) {
            width += 76;
            minimum += 76;
        }
        auto* host = Window::create({.title = tr("PC Apps"),
                                     .size = {std::min(width, area.w - 24), std::min(extra ? 560.f : 508.f, area.h - 16)},
                                     .minSize = {minimum, 470}});
        host->setContent<Library>(host, result, target);
        host->show();
        host->activate();
    };
    return app.run();
}
