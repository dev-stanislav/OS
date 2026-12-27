#include "desktop.h"

#include <ctime>

namespace luma
{
namespace
{
enum Panel { Apps, Controls, Calendar };
Panel current = Apps;
class Overlay final : public View
{
    Panel mode;
    TextField* search = nullptr;
    vector<Image> presets;
    struct Result {
        string name, app, path;
        Icon icon;
    };
    vector<Result> matches, files;
    int hover = -1, selected = 0, first = 0;
    int month = 0, year = 0;
    Rect sheet;
    static constexpr int columns = 5;
    int page = columns * 2;
    vector<string> papers = {"swell", "tide-light", "aperture-light", "dunes-light", "horizon-dark"};
    Rect slot(int i) const
    {
        float w = (sheet.w - 30) / columns;
        return {sheet.x + 15 + i % columns * w, sheet.y + 78 + i / columns * 100.f, w, 96};
    }
    Rect wallpaper(int i) const { return {sheet.x + 18 + 66 * i, sheet.y + 199, 60, 48}; }
    Rect row(int i) const { return {sheet.x + 16, sheet.y + 56 + 49 * i, sheet.w - 32, 43}; }
    Rect arrow(int i) const { return {sheet.right() - 85 + i * 34, sheet.y + 16, 30, 30}; }
    int at(Point pt) const
    {
        if (mode == Apps) {
            for (int i = 0; i < page && first + i < int(matches.size()); i++)
                if (slot(i).contains(pt)) return first + i;
        } else if (mode == Controls) {
            for (int i = 0; i < 2; i++)
                if (row(i).contains(pt)) return i;
            for (int i = 0; i < int(papers.size()); i++)
                if (wallpaper(i).contains(pt)) return 2 + i;
        } else
            for (int i = 0; i < 2; i++)
                if (arrow(i).contains(pt)) return i;
        return -1;
    }
    void filter(const string& s)
    {
        matches.clear();
        for (auto& a : ui.installed)
            if (s.empty() || base::matches(a.name, s) || base::matches(a.id, s) ||
                base::matches(base::join(a.keywords, " "), s))
                matches.push_back({a.name, a.id, "", Icon(a.icon)});
        if (!s.empty()) {
            for (auto& file : files)
                if (base::matches(file.name, s)) matches.push_back(file);
            if (base::startsWith(s, "https://") || base::startsWith(s, "http://"))
                matches.insert(matches.begin(), Result{s, "browser", s, Icon("apps/browser")});
        }
        first = selected = 0;
        hover = -1;
        invalidate(sheet);
    }
    void choose(int i)
    {
        if (i < 0 || i >= int(matches.size())) return;
        auto row = matches[i];
        if (!row.app.empty())
            launch(row.app, row.path.empty() ? vector<string>{} : vector<string>{row.path});
        else {
            dismissOverlay();
            open(row.path);
        }
    }
    void indexFiles()
    {
        auto seen = std::make_shared<vector<Result>>();
        auto guard = std::weak_ptr<int>(alive);
        runAsync(
            [seen] {
                std::set<string> unique;
                auto remember = [&](const string& p, bool folder) {
                    if (p.empty() || p[0] != '/' || !unique.insert(p).second) return;
                    seen->push_back({base::pathName(p), "", p, Icon::forFile(p, folder)});
                };
                for (auto& p : base::recentFiles())
                    remember(p, base::isDirectory(p));
                for (auto dir : {"Desktop", "Documents", "Downloads", "Pictures", "Music"}) {
                    string path = base::userDir(dir);
                    remember(path, true);
                    vector<base::DirEntry> entries;
                    if (!base::listDir(path, &entries)) continue;
                    int count = 0;
                    for (auto& e : entries) {
                        if (++count > 128) break;
                        if (!e.link) remember(e.path(path), e.directory);
                    }
                }
            },
            [this, seen, guard] {
                if (guard.expired()) return;
                files = std::move(*seen);
                if (!search->text().empty()) filter(search->text());
            });
    }
    std::shared_ptr<int> alive = std::make_shared<int>(0);
    bool navigate(const KeyEvent& e)
    {
        if (e.code == KEY_ESC) {
            dismissOverlay();
            return true;
        }
        if (mode != Apps || matches.empty()) return false;
        if (e.code == KEY_ENTER) {
            choose(selected);
            return true;
        }
        int d = 0;
        if (e.code == KEY_DOWN) d = columns;
        if (e.code == KEY_UP) d = -columns;
        if (e.code == KEY_TAB || (e.code == KEY_RIGHT && search->text().empty())) d = 1;
        if (e.code == KEY_LEFT && search->text().empty()) d = -1;
        if (!d) return false;
        selected = std::clamp(selected + d, 0, int(matches.size()) - 1);
        first = selected / page * page;
        invalidate(sheet);
        return true;
    }
    void apps(Painter& p)
    {
        Rect box = search->frame().inset({-38, -5, -10, -5});
        p.fill(box, 17, theme().dark ? 0x65233144 : 0x99ffffff);
        p.stroke(box, 17, 1, 0xaaffffff);
        p.icon("symbols/search", {box.x + 12, box.y + 11, 18, 18}, theme().textSecondary);
        if (matches.empty())
            p.text("Нічого не знайдено", sheet, theme().headline, theme().text, TextAlign::Center);
        for (int i = 0; i < page && first + i < int(matches.size()); i++) {
            auto& a = matches[first + i];
            Rect r = slot(i);
            if (hover == i + first || selected == i + first)
                p.fill(r.inset({3, 0}), 17, theme().dark ? 0x43ffffff : 0x70ffffff);
            p.icon(a.icon, r.centered({68, 68}).offset(0, -10));
            p.text(a.name, {r.x + 4, r.bottom() - 25, r.w - 8, 20}, {13, Weight::Medium}, theme().text,
                   TextAlign::Center);
        }
    }
    void controls(Painter& p)
    {
        p.text("Центр керування", {sheet.x + 22, sheet.y + 11, sheet.w - 40, 38}, {19, Weight::Bold},
               theme().text);
        for (int i = 0; i < 2; i++) {
            bool on = i ? ui.magnify : theme().dark;
            Rect r = row(i);
            p.fill(r, 16, hover == i ? 0x62ffffff : 0x29ffffff);
            p.icon(i ? "symbols/panel-bottom" : "symbols/moon", {r.x + 13, r.y + 11, 21, 21}, theme().text);
            p.text(i ? "Збільшення Dock" : "Темний режим", r.inset({45, 0, 58, 0}), {14, Weight::Medium},
                   theme().text);
            Rect track{r.right() - 54, r.center().y - 12, 42, 24};
            p.fill(track, 12, on ? 0xff147cff : 0x665e687e);
            p.circle({track.x + (on ? 30 : 12), track.center().y}, 10, 0xffffffff);
        }
        p.text("Шпалери", {sheet.x + 22, sheet.y + 160, sheet.w - 40, 32}, {15, Weight::SemiBold}, theme().text);
        for (int i = 0; i < int(papers.size()); i++) {
            auto r = wallpaper(i);
            p.imageFill(presets[i], r, 11);
            if (ui.wallpaper == path(i) || hover == i + 2) p.stroke(r.inset(-2), 13, 2, 0xffffffff);
        }
    }
    string path(int i) const { return "/System/Library/Wallpapers/" + papers[i] + ".jpg"; }
    void calendar(Painter& p)
    {
        time_t now = time(nullptr);
        tm today{};
        localtime_r(&now, &today);
        tm start{};
        start.tm_mon = month;
        start.tm_year = year;
        start.tm_mday = 1;
        start.tm_hour = 12;
        mktime(&start);
        int weekday = (start.tm_wday + 6) % 7;
        start.tm_mon++;
        start.tm_mday = 0;
        mktime(&start);
        p.text(base::monthName(month) + " " + std::to_string(year + 1900), {sheet.x + 24, sheet.y + 11, 210, 40},
               {18, Weight::Bold}, theme().text);
        for (int i = 0; i < 2; i++) {
            if (hover == i) p.fill(arrow(i), 15, 0x55ffffff);
            p.icon(i ? "symbols/chevron-right" : "symbols/chevron-left", arrow(i).inset(6), theme().text);
        }
        for (int i = 0; i < 7; i++) {
            Rect r{sheet.x + 18 + i * 42, sheet.y + 52, 42, 26};
            p.text(base::weekdayName((i + 1) % 7, true), r, theme().caption, theme().textSecondary,
                   TextAlign::Center);
        }
        for (int i = 1; i <= start.tm_mday; i++) {
            int cell = weekday + i - 1;
            Rect r{sheet.x + 18 + cell % 7 * 42, sheet.y + 80 + cell / 7 * 35, 42, 34};
            bool cur = today.tm_mon == month && today.tm_year == year && today.tm_mday == i;
            if (cur) p.circle(r.center(), 16, 0xff1578ff);
            p.text(std::to_string(i), r, theme().bodyStrong, cur ? 0xffffffff : theme().text, TextAlign::Center);
        }
    }

public:
    Overlay(Panel m, Rect s) : mode(m), sheet(s)
    {
        if (mode == Apps) {
            page = columns * std::clamp(int((sheet.h - 94) / 100), 1, 3);
            search = add<TextField>("", "Програми, файли або вебадреса");
            search->inlineFocus = false;
            search->plain = true;
            search->font = {16};
            search->onChange = [this](const string& s) { filter(s); };
            search->onKey = [this](const KeyEvent& e) { return navigate(e); };
            filter("");
            indexFiles();
        } else if (mode == Controls) {
            for (auto& name : papers)
                presets.push_back(Image::load("/System/Library/Wallpapers/thumbnails/" + name + ".jpg"));
        } else {
            time_t t = time(nullptr);
            tm now{};
            localtime_r(&t, &now);
            year = now.tm_year;
            month = now.tm_mon;
        }
    }
    void focusSearch()
    {
        if (search) window()->setFocus(search);
    }
    void arrange() override
    {
        if (search) search->setFrame({sheet.x + 57, sheet.y + 24, sheet.w - 86, 30});
    }
    void paint(Painter& p) override
    {
        if (mode == Apps) apps(p);
        if (mode == Controls) controls(p);
        if (mode == Calendar) calendar(p);
    }
    Cursor cursorAt(Point pt) override { return at(pt) >= 0 ? Cursor::Hand : Cursor::Arrow; }
    void mouseMove(const MouseEvent& e) override
    {
        int i = at(e.pos);
        if (i != hover) {
            hover = i;
            invalidate(sheet);
        }
    }
    bool mouseDown(const MouseEvent& e) override
    {
        if (!sheet.contains(e.pos)) {
            dismissOverlay();
            return true;
        }
        int i = at(e.pos);
        if (i < 0) return true;
        if (mode == Apps) {
            choose(i);
        } else if (mode == Controls) {
            if (i == 0) {
                if (!base::Prefs("appearance").set("mode", theme().dark ? "light" : "dark"))
                    message("Параметри", "Не вдалося записати параметри оформлення.");
            } else if (i == 1) {
                ui.magnify = !ui.magnify;
                base::Prefs("desktop").set("dock_magnify", ui.magnify);
            } else {
                ui.wallpaper = path(i - 2);
                base::Prefs("desktop").set("wallpaper", ui.wallpaper);
                ui.reloadWallpaper();
            }
        } else {
            month += i ? 1 : -1;
            if (month < 0) {
                month = 11;
                year--;
            }
            if (month >= 12) {
                month = 0;
                year++;
            }
        }
        invalidate(sheet);
        return true;
    }
};
void show(Panel mode)
{
    if (ui.overlay) {
        dismissOverlay();
        if (current == mode) return;
    }
    current = mode;
    auto s = ui.screen;
    Rect frame{0, 0, s.w, s.h};
    Rect r = mode == Apps ? frame.centered({std::min(620.f, s.w - 36),
                                            94.f + 100 * std::clamp((int(ui.installed.size()) + 4) / 5, 2, 3)})
             : mode == Controls ? Rect{s.w - 380, 40, 360, 268}
                                : Rect{s.w - 346, 40, 330, 310};
    Window* w = ui.overlay = shell::createSurface(LUMA_KIND_OVERLAY, frame, "Luma");
    auto* view = w->setContent<Overlay>(mode, r);
    w->onKey = [](const KeyEvent& e) {
        if (e.code != KEY_ESC) return false;
        dismissOverlay();
        return true;
    };
    w->onClosed = [w] {
        if (ui.overlay == w) ui.overlay = nullptr;
    };
    w->onDeactivate = [w] {
        if (ui.overlay == w) dismissOverlay();
    };
    shell::setMaterials(w, {{r, 26, LUMA_MATERIAL_HUD}});
    w->show();
    view->focusSearch();
}
}
void dismissOverlay()
{
    if (auto* w = ui.overlay) {
        ui.overlay = nullptr;
        w->destroy();
    }
}
void toggleLauncher()
{
    show(Apps);
}
void showControls()
{
    show(Controls);
}
void showCalendar()
{
    show(Calendar);
}
}
