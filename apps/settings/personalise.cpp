#include "panes.h"

namespace settings
{
namespace
{
class Picks final : public View
{
    bool papers;
    Names names;
    vector<Image> images;
    string selected;
    int hot = -1;
    Rect card(int i) const
    {
        float width = bounds().w / names.size();
        return {width * i + 3, 3, width - 6, bounds().h - 6};
    }
    int at(Point point) const
    {
        for (int i = 0; i < int(names.size()); i++)
            if (card(i).contains(point)) return i;
        return -1;
    }

public:
    explicit Picks(bool wallpapers) : papers(wallpapers)
    {
        if (papers) {
            selected = base::Prefs("desktop").get("wallpaper", "/System/Library/Wallpapers/swell.jpg");
            for (auto name : {"swell", "tide-light", "aperture-light", "dunes-light", "horizon-dark"}) {
                names.push_back("/System/Library/Wallpapers/" + string(name) + ".jpg");
                auto file = "/System/Library/Wallpapers/thumbnails/" + string(name) + ".jpg";
                images.push_back(Image::load(file));
            }
        } else {
            selected = base::Prefs("appearance").get("accent", "cobalt");
            names = accentNames();
        }
        cursor = Cursor::Hand;
    }
    void paint(Painter& p) override
    {
        auto& t = theme();
        for (int i = 0; i < int(names.size()); i++) {
            auto r = card(i);
            bool chosen = selected == names[i];
            if (papers) {
                p.imageFill(images[i], r.inset(3), 10);
                if (chosen || hot == i) p.stroke(r, 12, 2, chosen ? t.accent : t.textTertiary);
            } else {
                float size = std::min(15.f, r.w / 2 - 4);
                Color tone = accentColor(names[i], t.dark);
                p.circle(r.center(), size + (hot == i ? 1 : 0), tone);
                if (chosen) {
                    p.stroke(r.centered({size * 2 + 7, size * 2 + 7}), size + 4, 1.5f, tone);
                    p.icon("symbols/check", r.centered({17, 17}), 0xffffffff);
                }
            }
        }
    }
    void mouseMove(const MouseEvent& e) override
    {
        if (hot == at(e.pos)) return;
        hot = at(e.pos);
        invalidate();
    }
    void mouseLeave() override { hot = -1; invalidate(); }
    bool mouseDown(const MouseEvent& e) override
    {
        int i = at(e.pos);
        if (i < 0 || e.button != 1) return false;
        auto pref = papers ? "desktop" : "appearance";
        if (base::Prefs(pref).set(papers ? "wallpaper" : "accent", names[i]))
            selected = names[i];
        else
            showError(window(), "Параметри", "Не вдалося зберегти зміни.");
        invalidate();
        return true;
    }
};
}

void Pane::appearance()
{
    auto mode = base::Prefs("appearance").get("mode", "light");
    vector<SegmentedControl::Segment> choices{{"Світла"}, {"Темна"}, {"Авто"}};
    auto* style = add<SegmentedControl>(choices, mode == "auto" ? 2 : mode == "dark" ? 1 : 0, [this](int i) {
        result(base::Prefs("appearance").set("mode", i == 2 ? "auto" : i == 1 ? "dark" : "light"));
    });
    field("Тема", style, 237);
    section("Акцентний колір");
    field("", add<Picks>(false), 0, "", 66);
    options("Візуальні ефекти", "appearance", "effects", {"Прості", "Збалансовані", "Висока якість"},
            {"performance", "balanced", "high"}, "high");
    toggle("Зменшити прозорість", "appearance", "reduce_transparency", false);
    toggle("Зменшити рух", "appearance", "reduce_motion", false);
    toggle("Підвищити контраст", "appearance", "high_contrast", false);
}
void Pane::desktop()
{
    field("", add<Picks>(true), 0, "", 88);
    auto more = add<Button>("Усі шпалери", [] {
        auto r = base::launchApp("files", {"/System/Library/Wallpapers"});
        if (!r.ok) showError(nullptr, "Файли", r.error);
    });
    field("Фонове зображення", more, 134, "Правий клік на зображенні у Файлах", 58);
    toggle("Значки на робочому столі", "desktop", "show_icons", true);
    toggle("Збільшення Dock", "desktop", "dock_magnify", true);
    toggle("Прикріплення вікон до країв", "desktop", "snap", true);
    toggle("Анімація згортання", "desktop", "minimize_animation", true);
    options("Робочі простори", "desktop", "workspaces", {"1", "2", "3", "4", "5", "6"},
            {"1", "2", "3", "4", "5", "6"}, "3");
    options("Вимикати екран", "display", "blank_minutes", {"Ніколи", "Через 5 хв", "Через 10 хв", "Через 30 хв"},
            {"0", "5", "10", "30"}, "10");
    options("Блокувати сеанс", "security", "lock_minutes", {"Ніколи", "Через 1 хв", "Через 5 хв", "Через 15 хв"},
            {"0", "1", "5", "15"}, "0");
}
void Pane::input()
{
    section("Миша");
    level("Швидкість вказівника", "input", "pointer_speed", .4, 2.4, .1, 1.);
    level("Крок прокручування", "input", "scroll_speed", 1., 8., 1., 3.);
    toggle("Природне прокручування", "input", "natural_scroll", false);
    toggle("Поміняти кнопки місцями", "input", "left_handed", false);
    options("Подвійне натискання", "input", "double_click_ms",
            {"Швидке", "Звичайне", "Повільне"}, {"230", "400", "650"}, "400");
    section("Клавіатура");
    options("Перемикання розкладки", "input", "switch", {"Alt + Shift", "Ctrl + Shift", "Win + Пробіл"},
            {"alt_shift", "ctrl_shift", "super_space"}, "alt_shift");
    level("Затримка повтору", "input", "repeat_delay", 150, 800, 25, 400, true);
    level("Частота повтору", "input", "repeat_rate", 5, 60, 1, 30, true);
}
}
