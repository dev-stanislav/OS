#include "desktop.h"
#include <pcbridge/link.h>
#include <cmath>
#include <map>

namespace luma
{
namespace
{
constexpr float height = 162;
struct Tile {
    string id, title;
    Image image;
    float gain = 0, goal = 0;
    Rect box;
    int windows = 0;
    vector<Image> scaled{};

    void draw(Painter& p, Rect r)
    {
        // Position changes every tick, but most icons retain the same
        // pixel dimensions. Keep a few exact-size rasters for each tile.
        auto* gc = p.canvas();
        const auto& m = gc->state[std::min(gc->depth, GFX_STATE_MAX - 1)].matrix;
        if (!image || m.b != 0 || m.c != 0 || m.a <= 0 || m.d <= 0) {
            p.image(image, r);
            return;
        }
        auto snap = [](float x) { return int(std::floor(x + .5f)); };
        int x = snap(r.x * m.a + m.e), y = snap(r.y * m.d + m.f);
        int w = snap(r.right() * m.a + m.e) - x, h = snap(r.bottom() * m.d + m.f) - y;
        if (gfx_rect_empty(gfx_rect_intersect({x, y, w, h}, gfx_clip_bounds(gc)))) return;
        if (w < 1 || h < 1 || w >= image.width() || h >= image.height()) {
            p.image(image, r);
            return;
        }
        for (auto it = scaled.begin(); it != scaled.end(); ++it) {
            if (it->width() == w && it->height() == h) {
                p.image(*it, r);
                std::rotate(it, it + 1, scaled.end());
                return;
            }
        }
        // Do not pollute the cache with transient magnification sizes.
        auto* pixels = gain == goal ? gfx_surface_create(w, h) : nullptr;
        if (!pixels) {
            p.image(image, r);
            return;
        }
        gfx_canvas canvas;
        gfx_canvas_init(&canvas, pixels);
        Painter(&canvas).image(image, {0, 0, float(w), float(h)});
        gfx_canvas_finish(&canvas);
        if (scaled.size() == 4) scaled.erase(scaled.begin());
        scaled.emplace_back(pixels);
        p.image(scaled.back(), r);
    }
};
// Draw SVG paths once at the largest size. Animating only resamples the raster.
Image raster(const Icon& icon)
{
    auto* s = gfx_surface_create(108, 108);
    if (!s) return {};
    gfx_canvas c;
    gfx_canvas_init(&c, s);
    Painter(&c).icon(icon, {0, 0, 108, 108});
    gfx_canvas_finish(&c);
    return Image(s);
}
class Shelf final : public View
{
    vector<Tile> tiles;
    int hot = -1, timer = 0, pressed = -1;
    float step = 0, scale = 1;
    Rect glass, lastArea;
    std::map<uint32_t, Rect> iconSlots;
    void updateWindows()
    {
        // Count indicators on shell notifications, not on every frame.
        std::map<uint32_t, Rect> next;
        for (auto& tile : tiles) {
            int count = 0;
            Rect r = tile.box.offset(0, ui.screen.h - height);
            for (const auto& app : shell::apps()) {
                if (app.id != tile.id) continue;
                for (const auto& w : shell::windows()) {
                    if (w.kind != LUMA_KIND_NORMAL || w.client != app.client) continue;
                    ++count;
                    auto it = iconSlots.find(w.id);
                    if (it == iconSlots.end() || it->second.x != r.x || it->second.y != r.y ||
                        it->second.w != r.w || it->second.h != r.h)
                        shell::setIconRect(w.id, r);
                    next[w.id] = r;
                }
            }
            if (count != tile.windows)
                invalidate({tile.box.center().x - 18, glass.bottom() - 10, 36, 9});
            tile.windows = count;
        }
        iconSlots = std::move(next);
    }
    void redrawTiles()
    {
        float left = glass.x, right = glass.right(), top = glass.y;
        for (const auto& tile : tiles) {
            left = std::min(left, tile.box.x - 10);
            right = std::max(right, tile.box.right() + 3);
            top = std::min(top, tile.box.y - 3);
        }
        if (hot >= 0) {
            const Rect& b = tiles[hot].box;
            left = std::min(left, b.center().x - 108);
            right = std::max(right, b.center().x + 108);
            top = std::min(top, b.y - 36);
        }
        Rect current{left, top, right - left, height - top};
        if (!lastArea.empty()) {
            left = std::min(left, lastArea.x);
            right = std::max(right, lastArea.right());
            top = std::min(top, lastArea.y);
        }
        lastArea = current;
        invalidate({left, top, right - left, height - top});
    }
    bool separator(int i) const { return tiles[i].id == "trash"; }
    void position()
    {
        float total = 0;
        for (int i = 0; i < int(tiles.size()); i++)
            total += step + tiles[i].gain * 34 * scale + (separator(i) ? 15 : 0);
        float start = (ui.screen.w - total) / 2;
        for (int i = 0; i < int(tiles.size()); i++) {
            auto& t = tiles[i];
            if (separator(i)) start += 15;
            float extent = step + 34 * t.gain * scale;
            float size = extent + 3 * scale;
            t.box = {start - 1.5f * scale, height - 21 - size - 4 * t.gain, size, size};
            start += extent;
        }
    }
    void animate()
    {
        bool more = false;
        for (auto& t : tiles) {
            float delta = t.goal - t.gain;
            if (std::abs(delta) < .032f || theme().reduceMotion)
                t.gain = t.goal;
            else {
                t.gain += .44f * delta;
                more = true;
            }
        }
        position();
        redrawTiles();
        if (!more && timer) {
            stopTimer(timer);
            timer = 0;
        }
    }
    int hit(Point pt) const
    {
        for (int i = 0; i < int(tiles.size()); i++) {
            auto b = tiles[i].box;
            if (pt.x >= b.x && pt.x < b.right() && pt.y >= b.y - 3) return i;
        }
        return -1;
    }
    void hover(int index)
    {
        if (index == hot) return;
        hot = index;
        if (hot < 0)
            leavePreviews();
        else
            previewApp(tiles[hot].id, tiles[hot].box.center().x);
        for (int i = 0; i < int(tiles.size()); i++) {
            int d = std::abs(i - hot);
            tiles[i].goal = (ui.magnify && index >= 0) ? (d == 0   ? 1.f
                                                          : d == 1 ? .52f
                                                          : d == 2 ? .12f
                                                                   : 0.f)
                                                       : 0.f;
        }
        if (!timer) timer = startTimer(20, true, [this] { animate(); });
        // Resize the optical surface at the start/end of a swell only.
        float grow = 0;
        for (auto& tile : tiles)
            grow += tile.goal * 17 * scale;
        shell::setMaterials(window(), {{glass.inset({-grow, 0}), 29, LUMA_MATERIAL_DOCK}});
        animate();
        shell::setInputRegion(window(), {hot < 0 ? Rect{glass.x, glass.y, glass.w, glass.h + 12}
                                                 : Rect{glass.x - 34, 40, glass.w + 68, height - 40}});
    }
    void run(const string& id, bool fresh = false)
    {
        hidePreviews();
        if (id == "launcher") {
            toggleStart();
            return;
        }
        if (id == "controls") {
            showControls();
            return;
        }
        if (id == "trash") {
            base::makeDirs(base::trashDir(), 0700);
            open(base::trashDir());
            return;
        }
        auto group = appWindows(id);
        if (fresh || group.empty()) {
            launch(id);
            return;
        }
        if (group.size() > 1) {
            for (auto& item : tiles)
                if (item.id == id) previewApp(id, item.box.center().x, true);
            return;
        }
        auto& w = group.front();
        shell::windowAction(w.id, w.focused() && !w.minimized() ? LUMA_ACT_MINIMIZE : LUMA_ACT_RESTORE);
    }
    void refresh()
    {
        vector<string> ids = pins;
        ids.insert(ids.begin() + (ids.empty() ? 0 : 1), "launcher");
        for (auto& a : shell::apps())
            if (installedApp(a.id) && std::find(ids.begin(), ids.end(), a.id) == ids.end())
                ids.push_back(a.id);
        if (!installedApp("settings")) ids.push_back("controls");
        if (installedApp("files")) ids.push_back("trash");
        if (tiles.size() == ids.size()) {
            bool same = true;
            for (size_t i = 0; i < ids.size(); i++)
                if (ids[i] != tiles[i].id) same = false;
            if (same) return;
        }
        hidePreviews();
        hot = pressed = -1;
        vector<Tile> next;
        for (auto& id : ids) {
            auto found = std::find_if(tiles.begin(), tiles.end(), [&](auto& t) { return t.id == id; });
            if (found != tiles.end()) {
                next.push_back({id, found->title, found->image});
            } else if (id == "launcher")
                next.push_back({id, "Пуск", raster("apps/launcher")});
            else if (id == "controls")
                next.push_back({id, "Параметри", raster("apps/settings")});
            else if (id == "trash")
                next.push_back({id, "Кошик", raster("apps/trash")});
            else if (auto* app = installedApp(id))
                next.push_back({id, app->name, raster(app->icon)});
        }
        tiles = std::move(next);
        float n = float(tiles.size());
        scale = std::clamp((ui.screen.w - 114) / (n * 64 + 28), .35f, 1.f);
        step = 64 * scale;
        float w = n * step + 26 + (installedApp("files") ? 15 : 0);
        glass = {(ui.screen.w - w) / 2, height - 12 - (step + 16), w, step + 16};
        position();
        if (window()) {
            install();
            ui.updateIcons();
            invalidate();
        }
    }
    vector<string> pins;
    bool fresh = false;

public:
    Shelf()
    {
        cursor = Cursor::Hand;
        pins = pinnedApps();
        refresh();
        ui.reloadDock = [this] { refresh(); };
        ui.loadPins = [this] {
            pins = pinnedApps();
            refresh();
        };
        ui.updateIcons = [this] { updateWindows(); };
        updateWindows();
        for (int index = 0; index < 9; index++)
            for (bool spawn : {false, true})
                shell::setHotkey(KEY_1 + index, {.shift = spawn, .super = true}, [this, index, spawn](bool down) {
                    if (!down) return;
                    int number = 0;
                    for (auto& t : tiles)
                        if (installedApp(t.id) && number++ == index) {
                            run(t.id, spawn);
                            return;
                        }
                });
    }
    ~Shelf() override
    {
        if (timer) stopTimer(timer);
    }
    void install()
    {
        shell::setMaterials(window(), {{glass, 29, LUMA_MATERIAL_DOCK}});
        shell::setInputRegion(window(), {{glass.x, glass.y, glass.w, glass.h + 12}});
        shell::reserveEdge(window(), LUMA_EDGE_BOTTOM, height - glass.y + 5);
    }
    void paint(Painter& p) override
    {
        for (int i = 0; i < int(tiles.size()); i++) {
            auto& t = tiles[i];
            if (separator(i)) p.vline(t.box.x - 7, glass.y + 13, glass.h - 26, 0x62ffffff);
            Rect r = t.box;
            if (pressed == i) r = r.inset(3);
            t.draw(p, r);
            if (auto* app = running(t.id)) {
                int n = std::clamp(t.windows, 1, 4);
                for (int j = 0; j < n; j++)
                    p.circle({r.center().x + (j - (n - 1) * .5f) * 7, glass.bottom() - 6}, 2.3f,
                             theme().dark ? 0xfffcffff : 0xef0d2042);
                if (!app->badge.empty()) {
                    Rect badge{r.right() - 23, r.y + 2, 22, 22};
                    p.fill(badge, 11, 0xfffa414c);
                    p.text(app->badge, badge, {13, Weight::Bold}, 0xffffffff, TextAlign::Center);
                }
            }
        }
        if (hot >= 0 && !showingPreviews()) {
            const auto& t = tiles[hot];
            Font f{13, Weight::Medium};
            float w = std::min(f.width(t.title) + 26, 206.f);
            Rect r{std::clamp(t.box.center().x - w / 2, 2.f, bounds().w - w - 2), t.box.y - 33, w, 28};
            p.fill(r, 14, 0xeff8fcff);
            p.stroke(r, 14, 1, 0xafffffff);
            p.text(t.title, r, f, 0xff0c1934, TextAlign::Center);
        }
    }
    void mouseLeave() override { hover(-1); }
    void mouseMove(const MouseEvent& e) override { hover(hit(e.pos)); }
    bool mouseDown(const MouseEvent& e) override
    {
        if (e.button != 1 && e.button != 3) return false;
        fresh = e.mods.shift || e.button == 3;
        pressed = hit(e.pos);
        hover(pressed);
        if (pressed >= 0) invalidate(tiles[pressed].box.inset(-4));
        return true;
    }
    void mouseUp(const MouseEvent& e) override
    {
        int i = pressed;
        pressed = -1;
        if (i >= 0) invalidate(tiles[i].box.inset(-4));
        if (i >= 0 && i == hit(e.pos)) run(tiles[i].id, fresh);
    }

    static void shortcuts(Menu& menu, const string& id)
    {
        using pcbridge::Endpoint;
        using pcbridge::Helper;
        bool all = id == "launcher" || id == "pcapps";
        bool section = false;
        auto add = [&](const char* title, const char* icon, const char* command) {
            if (!section) menu.items.push_back(MenuItem::line());
            section = true;
            menu.items.emplace_back(title, [command] { runInput(command); }, Shortcut{}, Icon(icon));
        };
        if (all) {
            if (id == "launcher" && installedApp("pcapps")) add("Програми на ПК", "apps/pcapps", "pc");
            if (installedApp("winexe")) add("Програми Windows", "apps/winexe", "exe");
            if (installedApp("pcapps") && Endpoint(Helper::Desktop).port)
                add("Telegram Desktop", "symbols/message", "tg");
            if (installedApp("pcapps") && Endpoint(Helper::Steam).port) add("Steam", "symbols/game", "steam");
        }
        if ((all || id == "winexe") && installedApp("pcapps") && Endpoint(Helper::Wine).port)
            add("Wine", "symbols/display", "wine");
        if ((all || id == "terminal") && installedApp("terminal") && Endpoint(Helper::Codex).port) {
            section = false;
            add("Codex CLI", "symbols/code", "codex");
            add("Проєкти Codex…", "symbols/folder-open", "codex --projects");
            add("Термінал Linux", "apps/terminal", "dev");
        }
    }

    bool contextMenuAt(Point point) override
    {
        int i = hit(point);
        if (i < 0) return false;
        string id = tiles[i].id;
        hover(-1);
        hidePreviews();
        Menu menu;
        auto* app = installedApp(id);
        if (app) {
            auto group = appWindows(id);
            if (group.empty() || !app->singleInstance) {
                menu.items.emplace_back(group.empty() ? "Відкрити" : "Нове вікно", [id] { launch(id); });
                menu.items.push_back(MenuItem::line());
            }
            for (auto& w : group) {
                MenuItem item(w.title.empty() ? app->name : w.title,
                              [wid = w.id] { shell::windowAction(wid, LUMA_ACT_RESTORE); });
                item.checked = w.focused();
                menu.items.push_back(item);
            }
            if (!group.empty()) {
                menu.items.emplace_back("Згорнути всі вікна", [group] {
                    for (auto& w : group)
                        if (!w.minimized()) shell::windowAction(w.id, LUMA_ACT_MINIMIZE);
                });
                menu.items.emplace_back("Закрити всі вікна", [group] {
                    for (auto& w : group) shell::windowAction(w.id, LUMA_ACT_CLOSE);
                });
                menu.items.push_back(MenuItem::line());
            }
            bool pinned = std::find(pins.begin(), pins.end(), id) != pins.end();
            menu.items.emplace_back(pinned ? "Відкріпити від Dock" : "Закріпити в Dock",
                                    [id, pinned] { pinApp(id, !pinned); });
        } else
            menu.items.emplace_back("Відкрити", [this, id] { run(id); });
        shortcuts(menu, id);
        menu.items.push_back(MenuItem::line());
        menu.items.emplace_back("Диспетчер завдань", [] { launch("activity"); }, "Ctrl+Shift+Esc");
        menu.popup(this, point);
        return true;
    }
};
}
void makeDock()
{
    ui.dock = shell::createSurface(LUMA_KIND_DOCK, {0, ui.screen.h - height, ui.screen.w, height}, "Dock");
    auto* shelf = ui.dock->setContent<Shelf>();
    ui.shelf = shelf;
    ui.dock->show();
    shelf->install();
}
}
