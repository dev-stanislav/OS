// The server owns keyboard focus and the order of the Alt+Tab cycle.
// This surface only shows its current selection, including minimised windows.
#include "desktop.h"

namespace luma
{
namespace
{
Window* hud = nullptr;
View* content = nullptr;
constexpr float row = 96;
vector<shell::WindowInfo> visibleWindows()
{
    vector<shell::WindowInfo> all;
    for (const auto& item : shell::windows())
        if (item.kind == LUMA_KIND_NORMAL || item.id == shell::switcherWindow()) all.push_back(item);
    return all;
}
class Switcher final : public View
{
public:
    void paint(Painter& p) override
    {
        auto windows = visibleWindows();
        if (windows.empty()) return;
        const auto selected = shell::switcherWindow();
        int index = 0;
        for (int i = 0; i < int(windows.size()); i++)
            if (windows[i].id == selected) index = i;
        const int n = std::min(int(windows.size()), std::max(1, int((bounds().w - 24) / row)));
        const int start = std::clamp(index - n / 2, 0, int(windows.size()) - n);
        for (int i = 0; i < n; i++) {
            const auto& w = windows[start + i];
            Rect slot{(bounds().w - n * row) / 2 + i * row, 12, row, 86};
            if (w.id == selected) {
                p.fill(slot, 20, theme().dark ? 0x44eff7ff : 0x82ffffff);
                p.stroke(slot, 20, 2, theme().accent);
            }
            string icon = "apps/launcher";
            for (auto& app : shell::apps())
                if (app.client == w.client) {
                    if (auto* bundle = installedApp(app.id)) icon = bundle->icon;
                    break;
                }
            p.icon(icon, slot.centered({72, 72}));
            if (w.minimized()) p.circle({slot.right() - 11, slot.bottom() - 10}, 4, theme().accent);
        }
        p.text(windows[index].title, {14, 101, bounds().w - 28, 28}, {14, Weight::SemiBold}, theme().text,
               TextAlign::Center);
    }
};
}
void switchWindows(int action)
{
    if (action == 4 || action == 5 || !shell::switcherWindow()) {
        if (hud) hud->destroy();
        hud = nullptr;
        content = nullptr;
        return;
    }
    if (!hud) {
        int n = std::clamp(int(visibleWindows().size()), 1, std::max(1, int((ui.screen.w - 64) / row)));
        Rect frame = Rect{0, 0, ui.screen.w, ui.screen.h}.centered({std::max(248.f, n * row + 24), 136});
        hud = shell::createSurface(LUMA_KIND_NOTIFICATION, frame, "Перемикання вікон");
        content = hud->setContent<Switcher>();
        shell::setMaterials(hud, {{{0, 0, frame.w, frame.h}, 26, LUMA_MATERIAL_HUD}});
        hud->show();
        shell::setInputRegion(hud, {{0, 0, 0, 0}});
    }
    content->invalidate();
}
}
