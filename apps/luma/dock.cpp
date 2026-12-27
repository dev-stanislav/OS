#include "desktop.h"
#include <cmath>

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
    Rect glass;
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
        invalidate();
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
    void run(int i)
    {
        if (i < 0) return;
        const string& id = tiles[i].id;
        if (id == "launcher")
            toggleLauncher();
        else if (id == "controls")
            showControls();
        else if (id == "trash") {
            base::makeDirs(base::trashDir(), 0700);
            open(base::trashDir());
        } else
            launch(id);
    }

public:
    Shelf()
    {
        cursor = Cursor::Hand;
        auto add = [this](string id, string name, string icon) { tiles.push_back({id, name, raster(icon)}); };
        auto pin = [&](const string& id) {
            if (auto* app = installedApp(id)) add(id, app->name, app->icon);
        };
        pin("files");
        add("launcher", "Застосунки", "apps/launcher");
        for (auto id : {"browser", "editor", "terminal", "calculator", "gallery", "hello"})
            pin(id);
        add("controls", "Параметри", "apps/settings");
        if (installedApp("files")) add("trash", "Кошик", "apps/trash");
        float n = float(tiles.size());
        scale = std::clamp((ui.screen.w - 114) / (n * 64 + 28), .5f, 1.f);
        step = 64 * scale;
        float w = n * step + 26 + (installedApp("files") ? 15 : 0);
        glass = {(ui.screen.w - w) / 2, height - 12 - (step + 16), w, step + 16};
        position();
        ui.updateIcons = [this] {
            for (auto& w : shell::windows())
                for (auto& tile : tiles)
                    if (auto* a = running(tile.id); a && a->client == w.client)
                        shell::setIconRect(w.id, tile.box.offset(0, ui.screen.h - height));
        };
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
            const auto& t = tiles[i];
            if (separator(i)) p.vline(t.box.x - 7, glass.y + 13, glass.h - 26, 0x62ffffff);
            Rect r = t.box;
            if (pressed == i) r = r.inset(3);
            p.image(t.image, r);
            if (auto* app = running(t.id)) {
                p.circle({r.center().x, glass.bottom() - 6}, 2.5f, theme().dark ? 0xfffcffff : 0xef0d2042);
                if (!app->badge.empty()) {
                    Rect badge{r.right() - 23, r.y + 2, 22, 22};
                    p.fill(badge, 11, 0xfffa414c);
                    p.text(app->badge, badge, {13, Weight::Bold}, 0xffffffff, TextAlign::Center);
                }
            }
        }
        if (hot >= 0) {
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
        if (e.button != 1) return false;
        pressed = hit(e.pos);
        hover(pressed);
        invalidate();
        return true;
    }
    void mouseUp(const MouseEvent& e) override
    {
        int i = pressed;
        pressed = -1;
        invalidate();
        if (i >= 0 && i == hit(e.pos)) run(i);
    }
    bool contextMenuAt(Point point) override
    {
        int i = hit(point);
        if (i < 0) return false;
        Menu menu({{"Відкрити", [this, i] { run(i); }}});
        if (auto* a = running(tiles[i].id)) {
            for (auto& w : shell::windows())
                if (w.client == a->client)
                    menu.items.emplace_back(w.title, [id = w.id] { shell::windowAction(id, LUMA_ACT_FOCUS); });
            menu.items.push_back(MenuItem::line());
            menu.items.emplace_back("Завершити",
                                    [client = a->client] { shell::appAction(client, LUMA_APP_QUIT); });
        }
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
