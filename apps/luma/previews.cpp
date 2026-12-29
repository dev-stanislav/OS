#include "desktop.h"

namespace luma
{
vector<shell::WindowInfo> appWindows(const string& id)
{
    vector<shell::WindowInfo> group;
    for (auto& w : shell::windows()) {
        if (w.kind != LUMA_KIND_NORMAL) continue;
        for (auto& a : shell::apps())
            if (a.client == w.client && a.id == id) {
                group.push_back(w);
                break;
            }
    }
    return group;
}

namespace
{
Window* popup = nullptr;
int upcoming = 0, dismiss = 0;
constexpr float slot = 210, height = 164;

void cancel(int& id)
{
    if (id) stopTimer(id);
    id = 0;
}

class Previews final : public View
{
    string app;
    vector<shell::WindowInfo> members;
    std::map<uint32_t, Image> images;
    std::shared_ptr<int> token = std::make_shared<int>(1);
    int capacity, timer = 0, first = 0, hot = -1, pending = 0;
    uint32_t pressed = 0;
    bool closeHot = false, closePressed = false;

    Rect card(int i) const { return {8 + (i - first) * slot, 8, slot - 4, height - 16}; }
    Rect closeBox(int i) const
    {
        auto r = card(i);
        return {r.right() - 30, r.y + 3, 25, 25};
    }
    int at(Point pt) const
    {
        for (int i = first; i < first + capacity && i < int(members.size()); i++)
            if (card(i).contains(pt)) return i;
        return -1;
    }
    void capture()
    {
        if (pending) return;
        std::weak_ptr<int> guard = token;
        for (int i = first; i < first + capacity && i < int(members.size()); i++) {
            auto id = members[i].id;
            ++pending;
            shell::capture(id, {}, false, [this, id, guard](Image frame) {
                if (guard.expired()) return;
                --pending;
                if (!frame) return;
                // Keep only the thumbnail, even when previewing multiple large windows.
                auto* scaled = gfx_surface_create(376, 210);
                if (!scaled) return;
                gfx_canvas canvas;
                gfx_canvas_init(&canvas, scaled);
                Painter(&canvas).imageFit(frame, {0, 0, 376, 210});
                gfx_canvas_finish(&canvas);
                images[id] = Image(scaled);
                invalidate();
            });
        }
    }

public:
    Previews(string id, vector<shell::WindowInfo> group, int fit)
        : app(std::move(id)), members(std::move(group)), capacity(fit)
    {
        capture();
        timer = startTimer(1500, true, [this] {
            auto next = appWindows(app);
            if (next.size() != members.size()) {
                hidePreviews();
                return;
            }
            for (size_t i = 0; i < next.size(); i++)
                if (next[i].id != members[i].id) {
                    hidePreviews();
                    return;
                }
            members = std::move(next);
            capture();
        });
    }
    ~Previews() override { stopTimer(timer); }
    void mouseEnter() override { cancel(dismiss); }
    void mouseLeave() override
    {
        hot = -1;
        leavePreviews();
        invalidate();
    }
    void mouseMove(const MouseEvent& e) override
    {
        cancel(dismiss);
        int i = at(e.pos);
        bool onClose = i >= 0 && closeBox(i).contains(e.pos);
        if (i == hot && onClose == closeHot) return;
        hot = i;
        closeHot = onClose;
        invalidate();
    }
    bool mouseDown(const MouseEvent& e) override
    {
        int i = at(e.pos);
        if (i < 0 || e.button != 1) return false;
        pressed = members[i].id;
        closePressed = closeBox(i).contains(e.pos);
        return true;
    }
    void mouseUp(const MouseEvent& e) override
    {
        int i = at(e.pos);
        uint32_t id = pressed;
        pressed = 0;
        if (i < 0 || members[i].id != id || closeBox(i).contains(e.pos) != closePressed) return;
        shell::windowAction(id, closePressed ? LUMA_ACT_CLOSE : LUMA_ACT_RESTORE);
        hidePreviews();
    }
    bool scroll(const ScrollEvent& e) override
    {
        if (capacity >= int(members.size()) || !e.dy) return false;
        first = std::clamp(first + (e.dy > 0 ? 1 : -1), 0, int(members.size()) - capacity);
        capture();
        invalidate();
        return true;
    }
    void paint(Painter& p) override
    {
        auto& t = theme();
        for (int i = first; i < first + capacity && i < int(members.size()); i++) {
            auto& w = members[i];
            Rect r = card(i);
            bool active = i == hot;
            p.fill(r, 14, active ? t.hover : 0x18ffffff);
            if (active) p.stroke(r, 14, 1.5f, t.accent);
            Rect box{r.x + 9, r.y + 32, r.w - 18, 106};
            auto it = images.find(w.id);
            if (it != images.end() && it->second)
                p.imageFit(it->second, box, 7);
            else if (auto* a = installedApp(app))
                p.icon(a->icon, box.centered({56, 56}));
            string title = w.title;
            if (capacity < int(members.size()))
                title = base::format("%d/%d  ", i + 1, int(members.size())) + title;
            p.text(title, {r.x + 11, r.y + 5, r.w - 44, 21}, t.bodyStrong, t.text);
            bool danger = active && closeHot;
            if (danger) p.fill(closeBox(i), 12, t.dangerFill);
            p.icon("symbols/close", closeBox(i).inset(6), danger ? t.onAccent : t.textSecondary);
        }
    }
};
}

bool showingPreviews()
{
    return popup != nullptr;
}

void hidePreviews()
{
    cancel(upcoming);
    cancel(dismiss);
    if (!popup) return;
    auto* old = popup;
    popup = nullptr;
    old->destroy();
    ui.shelf->invalidate();
}

void leavePreviews()
{
    cancel(upcoming);
    cancel(dismiss);
    if (popup)
        dismiss = startTimer(290, false, [] {
            dismiss = 0;
            hidePreviews();
        });
}

void previewApp(const string& id, float center, bool immediate)
{
    hidePreviews();
    if (appWindows(id).empty() || ui.overlay) return;
    auto show = [id, center] {
        upcoming = 0;
        auto windows = appWindows(id);
        if (windows.empty() || ui.overlay) return;
        int count = std::min(int(windows.size()), std::max(1, int((ui.screen.w - 40) / slot)));
        float width = slot * count + 12;
        Rect frame{std::clamp(center - width / 2, 8.f, ui.screen.w - width - 8),
                   ui.screen.h - 128 - height, width, height};
        popup = shell::createSurface(LUMA_KIND_NOTIFICATION, frame, "Вікна");
        popup->setContent<Previews>(id, std::move(windows), count);
        shell::setMaterials(popup, {{{0, 0, width, height}, 21, LUMA_MATERIAL_HUD}});
        popup->show();
        ui.shelf->invalidate();
        // A keyboard shortcut can show previews without a mouse-leave event.
        dismiss = startTimer(6000, false, [] {
            dismiss = 0;
            hidePreviews();
        });
    };
    if (immediate)
        show();
    else
        upcoming = startTimer(540, false, show);
}
}
