#include "desktop.h"
#include <ctime>
#include <cstdlib>
#include <minios.h>

namespace luma
{
Menu systemMenu()
{
    return Menu({{"Про MiniOS", showAboutSystem},
                 {"Параметри системи…", showSettings, "Super+I"},
                 MenuItem::line(),
                 {"Заблокувати екран", lock, "Super+L"},
                 {"Вийти з облікового запису", logout},
                 MenuItem::line(),
                 {"Перезапустити…", [] { power(true); }},
                 {"Вимкнути…", [] { power(false); }},
                 MenuItem::line(),
                 {"Диспетчер завдань", [] { launch("activity"); }, "Ctrl+Shift+Esc"},
                 {"Виконати…", showRun, "Super+R"},
                 {"Знімок ділянки…", [] { takeScreenshot(Shot::Area); }, "Super+Shift+S"},
                 {"Знімок екрана", [] { takeScreenshot(Shot::Screen); }, "Print"},
                 {"Пуск", toggleStart, "Ctrl+Esc"}});
}
namespace
{
struct Action {
    Rect r;
    std::function<void()> fn;
};
class MenuBar final : public View
{
    vector<Action> actions;
    string stamp;
    bool connected = false;
    int hover = -1, timer = 0;
    int at(Point pt) const
    {
        for (int i = 0; i < int(actions.size()); i++)
            if (actions[i].r.contains(pt)) return i;
        return -1;
    }
    void timeChanged()
    {
        time_t now = time(nullptr);
        string next = base::formatDate(now, false) + "   " + base::formatTime(now);
        size_t count = 0;
        auto* nets = static_cast<si_netif*>(minios_sysinfo_list(SYSINFO_NETIFS, sizeof(si_netif), 0, &count));
        bool linked = false;
        for (size_t i = 0; nets && i < count; i++)
            if (!(nets[i].flags & 1) && nets[i].up && nets[i].running && nets[i].ipv4[0]) linked = true;
        free(nets);
        if (stamp != next || linked != connected) {
            connected = linked;
            stamp = next;
            invalidate();
        }
    }
    void action(Painter& p, Rect r, std::function<void()> fn)
    {
        if (hover == int(actions.size())) p.fill(r.inset({1, 2}), 8, 0x30ffffff);
        actions.push_back({r, std::move(fn)});
    }

public:
    MenuBar()
    {
        timeChanged();
        timer = startTimer(3000, true, [this] { timeChanged(); });
    }
    ~MenuBar() override { stopTimer(timer); }
    void paint(Painter& p) override
    {
        actions.clear();
        float w = bounds().w, h = panelHeight;
        constexpr Color white = 0xffffffff;
        Font f{14, Weight::Medium};
        Rect date{w - f.width(stamp) - 33, 0, f.width(stamp) + 22, h};
        action(p, date, showCalendar);
        p.text(stamp, date, f, white, TextAlign::Center);
        float end = date.x;
        auto symbol = [&](const Icon& glyph, std::function<void()> fn) {
            end -= 36;
            Rect r{end, 0, 36, h};
            action(p, r, fn);
            p.icon(glyph, r.centered({18, 18}), white);
        };
        symbol("symbols/sliders", showControls);
        symbol("symbols/search", toggleLauncher);
        if (w > 910)
            symbol(connected ? "symbols/ethernet" : "symbols/ethernet-off",
                   [] { launch("settings", {"settings://network"}); });
        auto layouts = shell::keyboardLayouts();
        if (layouts.size() > 1) {
            int index = shell::keyboardLayout();
            if (index >= 0 && index < int(layouts.size())) {
                end -= 34;
                Rect r{end, 0, 34, h};
                action(p, r,
                       [index, count = int(layouts.size())] { shell::setKeyboardLayout((index + 1) % count); });
                p.fill(r.centered({24, 17}), 4, 0xcaffffff);
                p.text(layouts[index], r, {11, Weight::Bold}, 0xff182645, TextAlign::Center);
            }
        }
        Rect logo{9, 0, 38, h};
        action(p, logo, [this, logo] { systemMenu().popupBelow(this, logo, 220); });
        // Luma's mark: a crescent and a small, offset satellite.
        p.circle({26, 16}, 9, white);
        p.circle({27, 15}, 6, 0xff548aff);
        p.circle({31, 12}, 5, white);
        float x = logo.right();
        auto addMenu = [&](const string& title, Menu menu, bool strong, uint32_t client = 0) {
            Font font{14, strong ? Weight::Bold : Weight::Medium};
            float width = font.width(title) + 21;
            if (x + width > end) return;
            Rect r{x, 0, width, h};
            action(p, r, [this, r, menu, client] {
                if (client) shell::appMenuOpening(client);
                menu.popupBelow(this, r, 168);
            });
            p.text(title, r, font, white, TextAlign::Center);
            x += width;
        };
        bool active = false;
        if (auto* app = shell::activeApp()) {
            auto items = shell::appMenus(app->client);
            for (const auto& item : items) {
                if (item.submenu.empty()) continue;
                addMenu(item.title, Menu(item.submenu), !active, app->client);
                active = true;
            }
        }
        if (!active) {
            addMenu("Luma", desktopMenu(), true);
            vector<MenuItem> apps;
            for (auto& a : ui.installed)
                apps.emplace_back(a.name, [id = a.id] { launch(id); }, Shortcut(), Icon(a.icon));
            addMenu("Програми", Menu(apps), false);
            addMenu("Вікно",
                    Menu({{"Показати всі вікна", [] { shell::showOverview(LUMA_OVERVIEW_ALL); }, "F3"},
                          {"Показати робочий стіл", [] { shell::showOverview(LUMA_OVERVIEW_DESKTOP); }}}),
                    false);
        }
    }
    void mouseMove(const MouseEvent& e) override
    {
        int i = at(e.pos);
        if (hover != i) {
            hover = i;
            invalidate();
        }
    }
    void mouseLeave() override
    {
        hover = -1;
        invalidate();
    }
    bool mouseDown(const MouseEvent& e) override
    {
        int i = at(e.pos);
        if (i < 0) return false;
        auto fn = actions[i].fn;
        fn();
        return true;
    }
};
}
void makePanel()
{
    ui.panel = shell::createSurface(LUMA_KIND_PANEL, {0, 0, ui.screen.w, panelHeight}, "Меню");
    ui.bar = ui.panel->setContent<MenuBar>();
    ui.panel->show();
    shell::reserveEdge(ui.panel, LUMA_EDGE_TOP, panelHeight);
}
}
