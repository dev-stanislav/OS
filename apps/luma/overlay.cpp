#include "desktop.h"
#include <pcbridge/apps.h>
#include <pcbridge/link.h>

#include <ctime>

namespace luma
{
namespace
{
enum Panel { Apps, Controls, Calendar, Start, Run };
enum ShortcutId { Home = -2, Documents = -3, Downloads = -4, Pictures = -5, Computer = -6,
                  Preferences = -7, Tasks = -8, Execute = -9, All = -10, Lock = -11, Shut = -12,
                  Before = -13, After = -14, Cancel = -15, Accept = -16 };
struct Link {
    int action;
    string title;
    Icon icon;
};
Panel current = Apps;
class Overlay final : public View
{
    Panel mode;
    TextField* search = nullptr;
    vector<Image> presets;
    struct Result {
        string name, app, path;
        Icon icon;
        bool snip = false;
    };
    vector<Result> matches, files;
    int hover = -1, selected = 0, first = 0;
    int month = 0, year = 0;
    Rect sheet;
    static constexpr int columns = 5;
    int page = columns * 2;
    string user;
    vector<string> pins;
    vector<Link> links;
    Rect resultBox(int i) const { return {sheet.x + 15, sheet.y + 92 + i * 48, sheet.w - 260, 46}; }
    Rect linkBox(int i) const { return {sheet.right() - 220, sheet.y + 84 + i * ((sheet.h - 144) / 7),
                                        206, (sheet.h - 144) / 7 - 2}; }
    Rect userBox() const { return {sheet.right() - 220, sheet.y + 16, 206, 54}; }
    Rect allBox() const { return {sheet.x + 16, sheet.bottom() - 54, 176, 38}; }
    Rect lockBox() const { return {sheet.right() - 216, sheet.bottom() - 54, 43, 38}; }
    Rect offBox() const { return {sheet.right() - 164, sheet.bottom() - 54, 145, 38}; }
    Rect stepBox(int i) const { return {sheet.right() - 310 + i * 30, sheet.bottom() - 50, 28, 30}; }
    Rect runButton(int i) const { return {sheet.right() - 260 + i * 122, sheet.bottom() - 57, 112, 34}; }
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
            if (first > 0 && pageButton(0).contains(pt)) return Before;
            if (first + page < int(matches.size()) && pageButton(1).contains(pt)) return After;
            for (int i = 0; i < page && first + i < int(matches.size()); i++)
                if (slot(i).contains(pt)) return first + i;
        } else if (mode == Run) {
            if (runButton(0).contains(pt)) return Cancel;
            if (runButton(1).contains(pt)) return Accept;
        } else if (mode == Start) {
            if (userBox().contains(pt)) return Home;
            for (int i = 0; i < int(links.size()); i++)
                if (linkBox(i).contains(pt)) return links[i].action;
            for (int i = 0; i < page && first + i < int(matches.size()); i++)
                if (resultBox(i).contains(pt)) return first + i;
            if (allBox().contains(pt)) return All;
            if (lockBox().contains(pt)) return Lock;
            if (offBox().contains(pt)) return Shut;
            if (first > 0 && stepBox(0).contains(pt)) return Before;
            if (first + page < int(matches.size()) && stepBox(1).contains(pt)) return After;
        } else if (mode == Controls) {
            for (int i = 0; i < 2; i++)
                if (row(i).contains(pt)) return i;
            for (int i = 0; i < int(papers.size()); i++)
                if (wallpaper(i).contains(pt)) return 2 + i;
            if (row(4).contains(pt)) return 2 + int(papers.size());
        } else
            for (int i = 0; i < 2; i++)
                if (arrow(i).contains(pt)) return i;
        return -1;
    }
    void filter(const string& s)
    {
        matches.clear();
        auto quick = mode == Start && s.empty();
        if (quick)
            for (auto& id : pins)
                if (auto* a = installedApp(id)) matches.push_back({a->name, id, "", Icon(a->icon)});
        if (!s.empty() && installedApp("pcapps")) {
            if (installedApp("terminal") && pcbridge::Endpoint(pcbridge::Helper::Codex).port) {
                if (base::matches("Codex CLI Linux кодекс", s))
                    matches.push_back({"Codex CLI · Linux", "terminal", "--command=codex", Icon("apps/terminal")});
                if (base::matches("Проєкти Codex projects", s))
                    matches.push_back({"Проєкти Codex", "terminal", "--command=codex --projects", Icon("apps/terminal")});
                if (base::matches("Термінал Linux dev Python tcc make", s))
                    matches.push_back({"Термінал Linux", "terminal", "--command=codex --dev", Icon("apps/terminal")});
            }
            int exact = pcbridge::find(s);
            if ((base::matches("Telegram Desktop", s) ||
                 (exact >= 0 && string(pcbridge::clients[exact].id) == "telegram")) &&
                !base::endsWith(base::lower(s), ".exe") && pcbridge::Endpoint(pcbridge::Helper::Desktop).port)
                matches.push_back({"Telegram Desktop · Linux", "pcapps", "--linux=telegram", Icon("apps/pcapps")});
            if ((base::matches("Steam Linux", s) || (exact >= 0 && string(pcbridge::clients[exact].id) == "steam")) &&
                !base::endsWith(base::lower(s), ".exe") && pcbridge::Endpoint(pcbridge::Helper::Steam).port)
                matches.push_back({"Steam · Linux", "pcapps", "--linux=steam", Icon("apps/pcapps")});
            if (base::matches("Wine Windows EXE MSI", s) && pcbridge::Endpoint(pcbridge::Helper::Wine).port)
                matches.push_back({"Wine", "pcapps", "--linux=wine", Icon("apps/winexe")});
            for (unsigned i = 0; i < pcbridge::count; ++i) {
                const auto& client = pcbridge::clients[i];
                if (exact != int(i) && !base::matches(client.title, s) && !base::matches(client.id, s)) continue;
                matches.push_back({string(client.title) + " · ПК", "pcapps",
                                   "--open=" + string(client.id), Icon("apps/pcapps")});
            }
            if (installedApp("browser") && pcbridge::Endpoint(pcbridge::Helper::Video).port) {
                if (base::matches("Telegram Web tgweb", s))
                    matches.push_back({"Telegram Web", "browser", "https://web.telegram.org/k/", Icon("apps/browser")});
                if (base::matches("Steam Store steamweb", s))
                    matches.push_back({"Steam Store", "browser", "https://store.steampowered.com/", Icon("apps/browser")});
            }
        }
        for (auto& a : ui.installed) {
            if (quick && std::find(pins.begin(), pins.end(), a.id) != pins.end()) continue;
            if (s.empty() || base::matches(a.name, s) || base::matches(a.id, s) ||
                base::matches(base::join(a.keywords, " "), s))
                matches.push_back({a.name, a.id, "", Icon(a.icon)});
        }
        if (!s.empty()) {
            if (base::matches("Знімок екрана Ножиці snippingtool screenshot", s))
                matches.push_back({"Знімок ділянки", "", "", Icon("symbols/screenshot"), true});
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
        if (row.snip)
            takeScreenshot(Shot::Area);
        else if (!row.app.empty())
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
        if (mode == Run && e.code == KEY_ENTER) {
            runInput(search->text());
            return true;
        }
        if ((mode != Apps && mode != Start) || matches.empty()) return false;
        if (e.code == KEY_ENTER) {
            choose(selected);
            return true;
        }
        int d = 0;
        if (e.code == KEY_DOWN) d = mode == Start ? 1 : columns;
        if (e.code == KEY_UP) d = mode == Start ? -1 : -columns;
        if (e.code == KEY_PAGEDOWN) d = page;
        if (e.code == KEY_PAGEUP) d = -page;
        if (e.code == KEY_TAB || (e.code == KEY_RIGHT && search->text().empty())) d = 1;
        if (e.code == KEY_LEFT && search->text().empty()) d = -1;
        if (!d) return false;
        selected = std::clamp(selected + d, 0, int(matches.size()) - 1);
        first = selected / page * page;
        invalidate(sheet);
        return true;
    }
    Rect pageButton(int i) const
    {
        return {i ? sheet.right() - 34 : sheet.x + 2, sheet.center().y - 12, 32, 32};
    }
    void turn(int distance)
    {
        if (matches.empty()) return;
        int last = (int(matches.size()) - 1) / page * page;
        first = std::clamp(first + distance * page, 0, last);
        selected = first;
        hover = -1;
        invalidate(sheet);
    }
    void activate(int id)
    {
        switch (id) {
        case Before: turn(-1); return;
        case After: turn(1); return;
        case Cancel: dismissOverlay(); return;
        case Accept: runInput(search->text()); return;
        case All: toggleLauncher(); return;
        case Home: launch("files", {base::homeDir()}); return;
        case Documents: launch("files", {base::userDir("Documents")}); return;
        case Downloads: launch("files", {base::userDir("Downloads")}); return;
        case Pictures: launch("files", {base::userDir("Pictures")}); return;
        case Computer: launch("files", {"/"}); return;
        case Tasks: launch("activity"); return;
        case Preferences: showSettings(); return;
        case Execute: showRun(); return;
        case Lock: lock(); return;
        case Shut: power(false); return;
        default: choose(id);
        }
    }
    void start(Painter& p)
    {
        auto& t = theme();
        Color lift = t.dark ? 0x29ffffff : 0x69ffffff;
        Rect left{sheet.x + 9, sheet.y + 9, sheet.w - 248, sheet.h - 18};
        p.fill(left, 20, t.dark ? 0x58222b3d : 0x62ffffff);
        Rect box = search->frame().inset({-37, -5, -9, -5});
        p.fill(box, 15, t.dark ? 0x8e151d2b : 0xbaffffff);
        p.stroke(box, 15, 1, t.separatorStrong);
        p.icon("symbols/search", {box.x + 12, box.y + 11, 18, 18}, t.textSecondary);
        p.text(search->text().empty() ? "Програми" : "Знайдено   " + std::to_string(matches.size()),
               {left.x + 17, left.y + 55, left.w - 35, 26}, {13, Weight::SemiBold}, t.textSecondary);
        if (matches.empty()) p.text("Нічого не знайдено", left, t.body, t.textSecondary, TextAlign::Center);
        for (int i = 0; i < page && first + i < int(matches.size()); i++) {
            int j = first + i;
            auto& entry = matches[j];
            Rect r = resultBox(i);
            bool active = hover >= 0 ? hover == j : selected == j;
            if (active) p.fill(r, 13, t.accent);
            p.icon(entry.icon, {r.x + 6, r.y + 2, 42, 42});
            p.text(entry.name, r.inset({55, 0, 35, 0}), {14, Weight::Medium}, active ? t.onAccent : t.text);
            if (!entry.app.empty() && std::find(pins.begin(), pins.end(), entry.app) != pins.end())
                p.icon("symbols/pin", {r.right() - 30, r.y + 16, 14, 14}, active ? t.onAccent : t.textTertiary);
        }
        Rect userRow = userBox();
        if (hover == Home) p.fill(userRow, 14, lift);
        p.icon("apps/users", {userRow.x, userRow.y, 54, 54});
        p.text(user, userRow.inset({59, 0, 2, 0}), {16, Weight::Bold}, t.text);
        p.hline(userRow.x + 6, userRow.bottom() + 5, userRow.w - 12, t.separatorStrong);
        for (int i = 0; i < int(links.size()); i++) {
            auto r = linkBox(i);
            if (hover == links[i].action) p.fill(r, 13, lift);
            p.icon(links[i].icon, {r.x + 10, r.center().y - 10, 20, 20}, t.accentText);
            p.text(links[i].title, r.inset({41, 0, 2, 0}), {14, Weight::Medium}, t.text);
        }
        auto b = allBox();
        if (hover == All) p.fill(b, 12, lift);
        p.icon("symbols/apps", {b.x + 10, b.y + 10, 18, 18}, t.accentText);
        p.text("Усі програми", b.inset({38, 0, 8, 0}), t.bodyStrong, t.text);
        for (int i = 0; i < 2; i++) {
            auto r = stepBox(i);
            bool enabled = i == 0 ? first > 0 : first + page < int(matches.size());
            if (!enabled) continue;
            if (hover == (i ? After : Before)) p.fill(r, 12, lift);
            p.icon(i ? "symbols/chevron-down" : "symbols/chevron-up", r.inset(6), t.text);
        }
        auto off = offBox();
        p.fill(lockBox(), 13, hover == Lock ? lift : t.hover);
        p.icon("symbols/lock", lockBox().centered({18, 18}), t.text);
        p.fill(off, 13, hover == Shut ? t.accentHover : t.accent);
        p.icon("symbols/power", {off.x + 16, off.y + 10, 18, 18}, t.onAccent);
        p.text("Вимкнути…", off.inset({43, 0, 7, 0}), t.bodyStrong, t.onAccent);
    }
    void command(Painter& p)
    {
        auto& t = theme();
        p.icon("apps/terminal", {sheet.x + 17, sheet.y + 15, 48, 48});
        p.text("Виконати", {sheet.x + 76, sheet.y + 16, 250, 26}, {18, Weight::Bold}, t.text);
        p.text("Введіть програму, команду, шлях або вебадресу.",
               {sheet.x + 76, sheet.y + 41, sheet.w - 93, 21}, t.body, t.textSecondary);
        Rect field = search->frame().inset({-12, -6});
        p.fill(field, 13, t.field);
        p.stroke(field, 13, 1, t.accent);
        for (int i = 0; i < 2; i++) {
            Rect r = runButton(i);
            bool hot = hover == (i ? Accept : Cancel);
            p.fill(r, 12, i ? (hot ? t.accentHover : t.accent) : (hot ? t.controlHover : t.control));
            p.text(i ? "Виконати" : "Скасувати", r, t.bodyStrong, i ? t.onAccent : t.text, TextAlign::Center);
        }
    }
    void apps(Painter& p)
    {
        Rect box = search->frame().inset({-38, -5, -10, -5});
        p.fill(box, 17, theme().dark ? 0x65233144 : 0x99ffffff);
        p.stroke(box, 17, 1, 0xaaffffff);
        p.icon("symbols/search", {box.x + 12, box.y + 11, 18, 18}, theme().textSecondary);
        if (int(matches.size()) > page) {
            if (first) p.icon("symbols/chevron-left", pageButton(0).inset(6), theme().text);
            if (first + page < int(matches.size()))
                p.icon("symbols/chevron-right", pageButton(1).inset(6), theme().text);
        }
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
        auto more = row(4);
        p.fill(more, 15, hover == 2 + int(papers.size()) ? 0x62ffffff : 0x28ffffff);
        p.icon("symbols/gear", {more.x + 13, more.y + 11, 21, 21}, theme().text);
        p.text("Усі параметри", more.inset({45, 0, 30, 0}), {14, Weight::Medium}, theme().text);
        p.icon("symbols/chevron-right", {more.right() - 30, more.y + 13, 17, 17}, theme().textSecondary);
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
        if (mode == Apps || mode == Run || mode == Start) {
            pins = pinnedApps();
            page = columns * std::clamp(int((sheet.h - 94) / 100), 1, 3);
            if (mode == Start) {
                page = std::max(1, int((sheet.h - 150) / 48));
                auto who = base::currentUser();
                user = who.fullName.empty() ? who.name : who.fullName;
                links = {{Documents, "Документи", "symbols/documents"},
                         {Downloads, "Завантаження", "symbols/download"},
                         {Pictures, "Зображення", "symbols/pictures"},
                         {Computer, "Комп’ютер", "symbols/desktop"},
                         {Preferences, "Панель керування", "symbols/gear"},
                         {Tasks, "Диспетчер завдань", "symbols/activity"},
                         {Execute, "Виконати…", "symbols/terminal"}};
            }
            search = add<TextField>("", mode == Run ? "Наприклад, notepad або ~/Documents" :
                                                     "Програми, файли або вебадреса");
            search->inlineFocus = false;
            search->plain = true;
            search->font = {16};
            search->onKey = [this](const KeyEvent& e) { return navigate(e); };
            if (mode != Run) {
                search->onChange = [this](const string& s) { filter(s); };
                filter("");
                indexFiles();
            }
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
        if (mode == Run)
            search->setFrame({sheet.x + 34, sheet.y + 86, sheet.w - 68, 28});
        else if (mode == Start)
            search->setFrame({sheet.x + 57, sheet.y + 24, sheet.w - 315, 30});
        else if (search)
            search->setFrame({sheet.x + 57, sheet.y + 24, sheet.w - 86, 30});
    }
    void paint(Painter& p) override
    {
        if (mode == Start) start(p);
        if (mode == Run) command(p);
        if (mode == Apps) apps(p);
        if (mode == Controls) controls(p);
        if (mode == Calendar) calendar(p);
    }
    Cursor cursorAt(Point pt) override { return at(pt) != -1 ? Cursor::Hand : Cursor::Arrow; }
    bool contextMenuAt(Point point) override
    {
        if (mode != Start && mode != Apps) return false;
        int i = at(point);
        if (i < 0 || i >= int(matches.size())) return false;
        auto entry = matches[i];
        if (entry.app.empty() || !entry.path.empty()) return false;
        bool pinned = std::find(pins.begin(), pins.end(), entry.app) != pins.end();
        Menu m({{"Відкрити", [entry] { launch(entry.app); }},
                {pinned ? "Відкріпити від Dock" : "Закріпити в Dock", [pinned, entry] {
                     pinApp(entry.app, !pinned);
                     dismissOverlay();
                 }},
                {"Ярлик на робочому столі", [entry] {
                     dismissOverlay();
                     if (auto* a = installedApp(entry.app)) ui.makeShortcut(a->bundle, a->name);
                 }}});
        m.popup(this, point);
        return true;
    }
    bool scroll(const ScrollEvent& e) override
    {
        if ((mode != Apps && mode != Start) || !e.dy) return false;
        turn(e.dy > 0 ? 1 : -1);
        return true;
    }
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
        if (i == -1 || e.button != 1) return true;
        if (mode == Apps || mode == Run || mode == Start) {
            activate(i);
            return true;
        } else if (mode == Controls) {
            if (i == 0) {
                if (!base::Prefs("appearance").set("mode", theme().dark ? "light" : "dark"))
                    message("Параметри", "Не вдалося записати параметри оформлення.");
            } else if (i == 1) {
                ui.magnify = !ui.magnify;
                base::Prefs("desktop").set("dock_magnify", ui.magnify);
            } else if (i >= 2 + int(papers.size())) {
                showSettings();
                return true;
            } else {
                if (base::Prefs("desktop").set("wallpaper", path(i - 2))) {
                    ui.wallpaper = path(i - 2);
                    ui.reloadWallpaper();
                }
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
    hidePreviews();
    if (ui.overlay) {
        dismissOverlay();
        if (current == mode) return;
    }
    current = mode;
    auto s = ui.screen;
    Rect frame{0, 0, s.w, s.h};
    Rect r = mode == Apps ? frame.centered({std::min(620.f, s.w - 36),
                                            94.f + 100 * std::clamp((int(ui.installed.size()) + 4) / 5, 2, 3)})
             : mode == Controls ? Rect{s.w - 380, 40, 360, 308}
                                : Rect{s.w - 346, 40, 330, 310};
    if (mode == Start) {
        float height = 150.f + 48 * std::clamp(int((s.h - 310) / 48), 4, 8);
        float width = std::min(624.f, s.w - 24);
        r = {(s.w - width) / 2, std::max(38.f, s.h - height - 108), width, height};
    }
    if (mode == Run) r = frame.centered({std::min(504.f, s.w - 32), 198});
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
void toggleStart()
{
    show(Start);
}
void showRun()
{
    show(Run);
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
