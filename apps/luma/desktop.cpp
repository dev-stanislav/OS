#include "desktop.h"
#include <sys/stat.h>

namespace luma
{
namespace
{
const string folder = "Desktop";
struct Item {
    string name, path;
    Icon icon;
    Point pos;
    Rect hit() const { return {pos.x, pos.y, 106, 92}; }
};
class Background final : public View
{
    Image wallpaper;
    vector<Item> items;
    int selected = -1;
    Point grab{};
    bool dragging = false, moved = false;
    std::unique_ptr<FileWatch> watch;
    string path = base::pathJoin(base::homeDir(), folder);
    int at(Point p) const
    {
        for (int i = int(items.size()) - 1; i >= 0; i--)
            if (items[i].hit().contains(p)) return i;
        return -1;
    }
    void newFolder()
    {
        auto name = base::uniqueName(path, "Нова папка");
        askText(nullptr, "Нова папка", "Назва папки", name, [this](bool ok, const string& name) {
            if (!ok || name.empty()) return;
            if (name == "." || name == ".." || name.find('/') != string::npos ||
                mkdir(base::pathJoin(path, name).c_str(), 0755))
                message("Не вдалося створити папку", "Перевірте назву папки.");
            else
                reload();
        });
    }
    void reload()
    {
        if (!ui.showIcons) {
            items.clear();
            selected = -1;
            invalidate();
            return;
        }
        vector<Item> next;
        if (installedApp("files")) {
            next.push_back({"MiniOS", "/", "files/disk", {}});
            next.push_back(
                {"Документи", base::pathJoin(base::homeDir(), "Documents"), "files/folder-documents", {}});
        }
        vector<base::DirEntry> files;
        if (base::listDir(path, &files))
            for (const auto& file : files) {
                string p = file.path(path);
                next.push_back({file.name, p, Icon::forFile(p, file.directory), {}});
            }
        int n = std::max(1, int((ui.screen.h - 138) / 98));
        base::Prefs pos("desktop-icons");
        for (size_t j = 0; j < next.size(); j++) {
            auto& it = next[j];
            string key = base::hex(it.path.data(), it.path.size());
            it.pos.x =
                std::clamp(float(pos.getInt(("x" + key).c_str(), int(ui.screen.w) - 116 - 110 * int(j / n))), 0.f,
                           ui.screen.w - 106);
            it.pos.y = std::clamp(float(pos.getInt(("y" + key).c_str(), 48 + 98 * int(j % n))), panelHeight,
                                  ui.screen.h - 182);
        }
        items = std::move(next);
        selected = -1;
        invalidate();
    }

public:
    Background()
    {
        focusable = true;
        base::makeDirs(path);
        watch = std::make_unique<FileWatch>(path, [this] { reload(); });
        ui.reloadFiles = [this] { reload(); };
        ui.reloadWallpaper = [this] {
            // Custom pictures come from the user. Check dimensions before decoding.
            string bytes;
            int w = 0, h = 0;
            const char* type = nullptr;
            struct stat st{};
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
        if (wallpaper)
            p.imageFill(wallpaper, bounds());
        else
            p.fill(bounds(), 0xff2277cf);
        p.gradient({0, 0, bounds().w, 112}, 0, 0x6c041937, 0x00041937);
        for (int i = 0; i < int(items.size()); i++) {
            auto& item = items[i];
            Rect hit = item.hit();
            if (!p.visible(hit)) continue;
            if (selected == i) {
                p.fill(hit, 13, 0x48ffffff);
                p.stroke(hit, 13, 1, 0xa8ffffff);
            }
            Rect image = hit.centered({62, 62}).offset(0, -10);
            p.icon(item.icon, image);
            Rect label = {hit.x + 2, hit.bottom() - 25, hit.w - 4, 22};
            if (selected == i) p.fill(label, 6, theme().accent);
            Font f{13, Weight::SemiBold};
            p.text(item.name, label.offset(0, 1), f, 0x99041a45, TextAlign::Center);
            p.text(item.name, label, f, 0xffffffff, TextAlign::Center);
        }
    }
    bool mouseDown(const MouseEvent& e) override
    {
        selected = at(e.pos);
        dragging = moved = false;
        invalidate();
        if (selected >= 0 && e.button == 1) {
            auto& item = items[selected];
            if (e.clicks == 2)
                open(item.path);
            else {
                grab = {e.pos.x - item.pos.x, e.pos.y - item.pos.y};
                dragging = true;
            }
        }
        return true;
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if (!dragging || selected < 0) return;
        auto& it = items[selected];
        moved = true;
        invalidate(it.hit());
        it.pos = {std::clamp(e.pos.x - grab.x, 0.f, bounds().w - 106),
                  std::clamp(e.pos.y - grab.y, panelHeight, bounds().h - 182)};
        invalidate(it.hit());
    }
    void mouseUp(const MouseEvent&) override
    {
        if (dragging && moved && selected >= 0) {
            auto& it = items[selected];
            auto key = base::hex(it.path.data(), it.path.size());
            base::Prefs("desktop-icons")
                .apply({{"x" + key, std::to_string(int(it.pos.x))}, {"y" + key, std::to_string(int(it.pos.y))}});
        }
        dragging = false;
    }
    bool keyDown(const KeyEvent& e) override
    {
        if (e.code == KEY_ENTER && selected >= 0) {
            open(items[selected].path);
            return true;
        }
        if (e.is(KEY_N, {.shift = true, .ctrl = true})) {
            newFolder();
            return true;
        }
        return false;
    }
    bool contextMenuAt(Point point) override
    {
        selected = at(point);
        Menu m = desktopMenu();
        if (selected >= 0) {
            string file = items[selected].path;
            m.items.insert(m.items.begin(), MenuItem("Відкрити", [file] { open(file); }));
        } else
            m.items.insert(m.items.begin(), MenuItem("Нова папка", [this] { newFolder(); }, "Ctrl+Shift+N"));
        m.popup(this, point);
        invalidate();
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
    return Menu({{"Відкрити робочий стіл", [] { open(base::pathJoin(base::homeDir(), folder)); }, "Super+E"},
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
