#include "desktop.h"
#include <minikit/fileactions.h>
#include <cmath>
#include <sys/stat.h>

namespace luma
{
namespace
{
const string folder = "Desktop";
struct Item {
    string name, path;
    Icon icon;
    Point pos{};
    bool pinned = false, link = false, directory = false;
    Rect hit() const { return {pos.x, pos.y, 106, 92}; }
};
class Background final : public View
{
    Image wallpaper, fitted;
    Rect progressBox() const { return {bounds().center().x - 160, bounds().h - 153, 320, 36}; }
    void paintWallpaper(Painter& p)
    {
        Rect r = bounds();
        if (!wallpaper) {
            p.fill(r, 0xff2277cf);
            return;
        }
        // Fit once per wallpaper / display scale. The resulting bitmap
        // supports clipped row copies when the user drags desktop icons.
        auto* gc = p.canvas();
        const auto& m = gc->state[std::min(gc->depth, GFX_STATE_MAX - 1)].matrix;
        int w = int(r.w * m.a + .5f), h = int(r.h * m.d + .5f);
        if (w <= 0 || h <= 0 || m.b || m.c || int64_t(w) * h > 4194304) {
            p.imageFill(wallpaper, r);
            return;
        }
        if (wallpaper.width() == w && wallpaper.height() == h) {
            p.image(wallpaper, r);
            return;
        }
        if (fitted.width() != w || fitted.height() != h) {
            fitted = {};
            if (auto* surface = gfx_surface_create(w, h)) {
                gfx_canvas canvas;
                gfx_canvas_init(&canvas, surface);
                Painter(&canvas).imageFill(wallpaper, {0, 0, float(w), float(h)});
                gfx_canvas_finish(&canvas);
                surface->opaque = wallpaper.surface()->opaque;
                fitted = Image(surface);
            }
        }
        if (fitted) p.image(fitted, r);
        else p.imageFill(wallpaper, r);
    }
    vector<Item> items;
    std::set<string> selected, anchor;
    int current = -1, target = -1;
    Point grab{}, origin{};
    Rect band{};
    bool dragging = false, moved = false, choosing = false;
    std::unique_ptr<FileWatch> watch, trashWatch;
    string path = base::userDir("Desktop");
    FileActions actions;
    using Paths = FileActions::Paths;
    int at(Point p, int except = -1) const
    {
        for (int i = int(items.size()) - 1; i >= 0; i--)
            if (i != except && items[i].hit().contains(p)) return i;
        return -1;
    }
    Paths files() const
    {
        Paths out;
        for (auto& it : items)
            if (!it.pinned && selected.count(it.path)) out.push_back(it.path);
        return out;
    }
    void select(int i)
    {
        for (int k = 0; k < int(items.size()); ++k)
            if ((k == i) != bool(selected.count(items[k].path))) invalidate(items[k].hit());
        selected.clear();
        current = i;
        if (i >= 0) selected.insert(items[i].path);
    }
    void activate(const string& file)
    {
#ifdef MINIOS_X11
        // Valve places a shortcut on first launch. Never execute arbitrary
        // commands from desktop files dropped into the live user's home.
        if (file == base::pathJoin(path, "steam.desktop") && installedApp("steamvm")) {
            launch("steamvm");
            return;
        }
#endif
        string actual = resolveShortcut(file);
        for (auto& app : ui.installed)
            if (app.bundle == actual) {
                launch(app.id);
                return;
            }
        open(actual);
    }
    void reload(const string& focus = "", bool arrange = false)
    {
        string before = current >= 0 ? items[current].path : "";
        dragging = moved = choosing = false;
        current = target = -1;
        items.clear();
        if (!ui.showIcons) {
            selected.clear();
            invalidate();
            return;
        }
        if (installedApp("files")) {
            items.push_back({"MiniOS", "/", "files/disk", {}, true, false, true});
            items.push_back({"Документи", base::userDir("Documents"), "files/folder-documents", {}, true, false, true});
            auto icon = base::trashItems().empty() ? "apps/trash" : "apps/trash-full";
            items.push_back({"Кошик", base::trashDir(), icon, {}, true, false, true});
        }
        vector<base::DirEntry> content;
        int rows = std::max(1, int((ui.screen.h - 138) / 98));
        int capacity = rows * std::max(1, int(ui.screen.w / 110));
        if (base::listDir(path, &content))
            for (const auto& file : content) {
                if (int(items.size()) >= capacity) break;
                string p = file.path(path);
#ifdef MINIOS_X11
                if (file.name == "steam.desktop" && !file.directory && installedApp("steamvm")) {
                    items.push_back({"Steam", p, "apps/steamvm", {}, false, true, false});
                    continue;
                }
#endif
                Icon icon = Icon::forFile(p, file.directory);
                if (file.link) {
                    string real = resolveShortcut(p);
                    icon = Icon::forFile(real, file.directory);
                    for (auto& a : ui.installed)
                        if (a.bundle == real) icon = Icon(a.icon);
                }
                items.push_back({file.name, p, icon, {}, false, file.link, file.directory});
            }
        base::Prefs positions("desktop-icons");
        std::set<string> keep;
        std::map<string, string> reset;
        for (int i = 0; i < int(items.size()); i++) {
            auto& it = items[i];
            auto key = base::hex(it.path.data(), it.path.size());
            auto slot = [&](int cell) {
                return Point{ui.screen.w - 116 - 110 * (cell / rows), 48.f + 98 * (cell % rows)};
            };
            auto cell = slot(i);
            it.pos.x = std::clamp(float(positions.getInt(("x" + key).c_str(), int(cell.x))), 0.f, ui.screen.w - 106);
            it.pos.y = std::clamp(float(positions.getInt(("y" + key).c_str(), int(cell.y))), panelHeight,
                                  ui.screen.h - 182);
            if (arrange) {
                it.pos = cell;
                reset["x" + key] = std::to_string(int(cell.x));
                reset["y" + key] = std::to_string(int(cell.y));
            }
            // A newly created document must not cover a manually placed one.
            auto overlap = [&] {
                for (int j = 0; j < i; j++)
                    if (items[j].hit().inset(5).intersects(it.hit().inset(5))) return true;
                return false;
            };
            for (int j = 0; j < capacity && overlap(); j++) it.pos = slot(j);
            if (focus.empty() ? selected.count(it.path) != 0 : it.path == focus) {
                keep.insert(it.path);
                if (before == it.path || it.path == focus) current = i;
            }
        }
        if (!reset.empty()) positions.apply(reset);
        selected = std::move(keep);
        invalidate();
    }
    void rename()
    {
        auto paths = files();
        if (paths.size() == 1) actions.renameItem(paths.front());
    }
    void dragTarget(Point p)
    {
        int i = at(p, current);
        if (i >= 0 && (!items[i].directory || items[i].link || items[i].path == "/" ||
                       selected.count(items[i].path))) i = -1;
        if (target != i) {
            if (target >= 0) invalidate(items[target].hit());
            target = i;
            if (target >= 0) invalidate(items[target].hit());
        }
    }

public:
    Background()
    {
        focusable = true;
        base::makeDirs(path);
        base::makeDirs(base::trashDir(), 0700);
        watch = std::make_unique<FileWatch>(path, [this] { reload(); });
        trashWatch = std::make_unique<FileWatch>(base::trashDir(), [this] { reload(); });
        actions.onChange = [this](const string& file) { reload(file); };
        actions.onProgress = [this] { invalidate(progressBox()); };
        ui.makeShortcut = [this](const string& source, const string& name) { actions.shortcut(source, name); };
        ui.reloadFiles = [this] { reload(); };
        ui.reloadWallpaper = [this] {
            string bytes;
            int w = 0, h = 0;
            const char* type = nullptr;
            struct stat st{};
            fitted = {};
            wallpaper = {};
            if (lstat(ui.wallpaper.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
                base::readFile(ui.wallpaper, &bytes, 16 << 20) &&
                gfx_image_info(bytes.data(), bytes.size(), &w, &h, &type) &&
                w > 0 && h > 0 && int64_t(w) * h <= 16000000)
                wallpaper = Image::decode(bytes.data(), bytes.size());
            if (!wallpaper) wallpaper = Image::load("/System/Library/Wallpapers/swell.jpg");
            invalidate();
        };
        ui.reloadWallpaper();
        reload();
    }
    void paint(Painter& p) override
    {
        paintWallpaper(p);
        Rect shade{0, 0, bounds().w, 112};
        if (p.visible(shade)) p.gradient(shade, 0, 0x6c041937, 0x00041937);
        for (int i = 0; i < int(items.size()); i++) {
            auto& item = items[i];
            Rect hit = item.hit();
            if (!p.visible(hit)) continue;
            bool active = selected.count(item.path) || i == target;
            if (active) {
                p.fill(hit, 13, 0x48ffffff);
                p.stroke(hit, 13, 1, 0xa8ffffff);
            }
            Rect image = hit.centered({62, 62}).offset(0, -10);
            p.icon(item.icon, image);
            if (item.link) {
                Rect marker{image.x + 4, image.bottom() - 19, 18, 18};
                p.fill(marker, 5, 0xffffffff);
                p.icon("symbols/arrow-up-right", marker.inset(2), 0xff096be6);
            }
            Rect label = {hit.x + 2, hit.bottom() - 25, hit.w - 4, 22};
            if (active) p.fill(label, 6, theme().accent);
            Font f{13, Weight::SemiBold};
            p.text(item.name, label.offset(0, 1), f, 0x99041a45, TextAlign::Center);
            p.text(item.name, label, f, 0xffffffff, TextAlign::Center);
        }
        if (choosing && !band.empty()) {
            p.fill(band, 4, 0x412578ff);
            p.stroke(band, 4, 1, 0xcfffffff);
        }
        if (actions.busy()) {
            auto r = progressBox();
            p.fill(r, 18, 0xce162139);
            p.text(actions.status(), r.inset({9, 0}), theme().bodyStrong, 0xffffffff, TextAlign::Center);
        }
    }
    bool mouseDown(const MouseEvent& e) override
    {
        int i = at(e.pos);
        dragging = moved = choosing = false;
        current = i;
        if (e.button != 1) return false;
        focus();
        if (i < 0) {
            if (!e.mods.ctrl) select(-1);
            choosing = true;
            anchor = selected;
            grab = e.pos;
            band = {};
        } else {
            auto& item = items[i];
            if (e.mods.ctrl || e.mods.shift) {
                if (!selected.erase(item.path)) selected.insert(item.path);
                invalidate(item.hit());
            } else if (!selected.count(item.path) || e.clicks == 2)
                select(i);
            if (e.clicks == 2)
                activate(item.path);
            else if (selected.count(item.path)) {
                grab = e.pos;
                origin = item.pos;
                dragging = true;
            }
        }
        return true;
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if (choosing) {
            invalidate(band);
            band = {std::min(e.pos.x, grab.x), std::min(e.pos.y, grab.y),
                    std::abs(e.pos.x - grab.x), std::abs(e.pos.y - grab.y)};
            for (auto& it : items) {
                bool on = it.hit().intersects(band) || anchor.count(it.path);
                if (on != bool(selected.count(it.path))) {
                    if (on) selected.insert(it.path);
                    else selected.erase(it.path);
                    invalidate(it.hit());
                }
            }
            invalidate(band);
            return;
        }
        if (!dragging || current < 0) return;
        auto& it = items[current];
        moved = true;
        invalidate(it.hit());
        it.pos = {std::clamp(origin.x + e.pos.x - grab.x, 0.f, bounds().w - 106),
                  std::clamp(origin.y + e.pos.y - grab.y, panelHeight, bounds().h - 182)};
        invalidate(it.hit());
        if (!it.pinned) dragTarget(e.pos);
    }
    void mouseUp(const MouseEvent&) override
    {
        if (choosing) {
            choosing = false;
            invalidate(band);
            band = {};
        }
        if (dragging && moved && current >= 0) {
            auto& it = items[current];
            if (target >= 0 && !it.pinned) {
                string to = items[target].path;
                invalidate(items[target].hit());
                invalidate(it.hit());
                target = -1;
                it.pos = origin;
                invalidate(it.hit());
                actions.transfer(files(), to, true);
            } else {
                auto key = base::hex(it.path.data(), it.path.size());
                base::Prefs("desktop-icons")
                    .apply({{"x" + key, std::to_string(int(it.pos.x))}, {"y" + key, std::to_string(int(it.pos.y))}});
            }
        }
        dragging = false;
    }
    int dragOver(const DragEvent& e) override
    {
        if (!e.data || !e.data->has("text/uri-list") || actions.busy()) return DropNone;
        current = -1;
        dragTarget(e.pos);
        return e.mods.shift && (e.offered & DropMove) ? DropMove : DropCopy;
    }
    void dragLeave() override
    {
        if (target >= 0) invalidate(items[target].hit());
        target = -1;
    }
    int dropped(const DragEvent& e) override
    {
        int action = dragOver(e);
        if (!action) return DropNone;
        actions.transfer(e.data->filePaths(), target < 0 ? path : items[target].path, action == DropMove);
        dragLeave();
        return action;
    }
    bool keyDown(const KeyEvent& e) override
    {
        if (e.is(KEY_ENTER, {.alt = true}) && current >= 0)
            actions.properties(items[current].path);
        else if (e.is(KEY_ENTER) && current >= 0)
            activate(items[current].path);
        else if (e.is(KEY_N, {.shift = true, .ctrl = true}))
            actions.create(path, true);
        else if (e.is(KEY_N, {.ctrl = true}))
            actions.create(path, false);
        else if (e.is(KEY_F2))
            rename();
        else if (e.is(KEY_F5))
            reload();
        else if (e.is(KEY_Z, {.ctrl = true, .alt = true}))
            actions.compress(files(), path);
        else if (e.is(KEY_X, {.ctrl = true, .alt = true})) {
            auto source = files();
            if (source.size() == 1 && FileActions::isArchive(source[0])) actions.unpack(source[0], path);
        }
        else if (e.is(KEY_C, {.ctrl = true}))
            actions.copy(files(), false);
        else if (e.is(KEY_X, {.ctrl = true}))
            actions.copy(files(), true);
        else if (e.is(KEY_V, {.ctrl = true}))
            actions.paste(path);
        else if (e.is(KEY_Z, {.ctrl = true}))
            actions.undo();
        else if (e.is(KEY_DELETE))
            actions.recycle(files());
        else if (e.is(KEY_A, {.ctrl = true})) {
            selected.clear();
            for (auto& it : items) {
                if (!it.pinned) selected.insert(it.path);
                invalidate(it.hit());
            }
        } else if (e.is(KEY_ESC)) {
            actions.cancel();
            select(-1);
        } else if (!items.empty() && (e.is(KEY_UP) || e.is(KEY_DOWN) || e.is(KEY_RIGHT) || e.is(KEY_LEFT))) {
            int n = std::max(1, int((ui.screen.h - 138) / 98));
            int delta = e.code == KEY_UP ? -1 : e.code == KEY_DOWN ? 1 : e.code == KEY_LEFT ? n : -n;
            select(std::clamp(current < 0 ? 0 : current + delta, 0, int(items.size()) - 1));
        } else
            return false;
        return true;
    }
    bool contextMenuAt(Point point) override
    {
        current = at(point);
        if (current < 0 || !selected.count(items[current].path)) select(current);
        Menu m;
        if (current >= 0) {
            auto item = items[current];
            auto paths = files();
            m.items.emplace_back("Відкрити", [this, item] { activate(item.path); });
            if (item.link)
                m.items.emplace_back("Розташування оригіналу", [item] {
                    open(base::pathParent(resolveShortcut(item.path)));
                });
            if (item.path == base::trashDir())
                m.items.emplace_back("Спорожнити кошик…", [this] { actions.empty(); });
            else if (!item.pinned) {
                m.items.push_back(MenuItem::line());
                m.items.emplace_back("Вирізати", [this, paths] { actions.copy(paths, true); }, "Ctrl+X");
                m.items.emplace_back("Скопіювати", [this, paths] { actions.copy(paths, false); }, "Ctrl+C");
                if (paths.size() == 1)
                    m.items.emplace_back("Перейменувати…", [this, item] { actions.renameItem(item.path); }, "F2");
                m.items.emplace_back("Стиснути в ZIP", [this, paths] { actions.compress(paths, path); }, "Ctrl+Alt+Z");
                if (paths.size() == 1 && !item.directory && FileActions::isArchive(item.path))
                    m.items.emplace_back("Розпакувати сюди", [this, item] { actions.unpack(item.path, path); });
                m.items.emplace_back("До кошика", [this, paths] { actions.recycle(paths); }, "Delete");
                if (item.directory && !item.link && clipboard::has("text/uri-list"))
                    m.items.emplace_back("Вставити в папку", [this, item] { actions.paste(item.path); });
            }
            m.items.push_back(MenuItem::line());
            if (item.path == "/")
                m.items.emplace_back("Властивості системи", [] { launch("settings", {"settings://system"}); });
            else
                m.items.emplace_back("Властивості", [this, item] { actions.properties(item.path); }, "Alt+Enter");
        } else {
            m.items.emplace_back("Нова папка…", [this] { actions.create(path, true); }, "Ctrl+Shift+N");
            m.items.emplace_back("Новий документ…", [this] { actions.create(path, false); }, "Ctrl+N");
            if (clipboard::has("text/uri-list"))
                m.items.emplace_back("Вставити", [this] { actions.paste(path); }, "Ctrl+V");
            if (actions.canUndo()) m.items.emplace_back("Скасувати дію", [this] { actions.undo(); }, "Ctrl+Z");
            m.items.emplace_back("Оновити", [this] { reload(); }, "F5");
            if (ui.showIcons) m.items.emplace_back("Вирівняти за сіткою", [this] { reload("", true); });
            m.items.push_back(MenuItem::line());
            auto rest = desktopMenu();
            for (auto& action : rest.items)
                m.items.push_back(action);
        }
        m.popup(this, point);
        return true;
    }
};
}
void makeDesktop()
{
    ui.desktop = shell::createSurface(LUMA_KIND_DESKTOP, {0, 0, ui.screen.w, ui.screen.h}, "Робочий стіл");
    ui.desktop->onClose = [] { return false; };
    ui.background = ui.desktop->setContent<Background>();
    ui.desktop->show();
}
Menu desktopMenu()
{
    return Menu({{"Відкрити робочий стіл", [] { open(base::pathJoin(base::homeDir(), folder)); }},
                 {"Застосунки", toggleLauncher, "Ctrl+Space"},
                 {"Огляд вікон", [] { shell::showOverview(LUMA_OVERVIEW_ALL); }, "F3"},
                 MenuItem::line(),
                 {ui.showIcons ? "Сховати значки" : "Показати значки", [] {
                      base::Prefs("desktop").set("show_icons", !ui.showIcons);
                  }},
                 {"Персоналізація…", [] { launch("settings", {"settings://desktop"}); }},
                 {"Параметри", showSettings, "Super+I"}});
}
}
