#include "panes.h"

namespace settings
{
void Pane::error(const string& message)
{
    showError(host, "Параметри", message);
}
void Pane::result(bool success)
{
    if (!success) error("Не вдалося зберегти зміни.");
}
void Pane::field(string title, View* control, float width, string note, float h)
{
    entries.push_back({std::move(title), std::move(note), control, height, h, width});
    height += h + 6;
}
void Pane::section(const string& name)
{
    field(name, nullptr, 0, "", 30);
}
void Pane::line(const string& title, const string& value)
{
    auto* label = add<Label>(value.empty() ? "—" : value, theme().body);
    label->align = TextAlign::Right;
    label->secondary = true;
    label->middleEllipsis = true;
    field(title, label, -1, "", 42);
}
void Pane::toggle(const string& title, const string& domain, const char* key, bool fallback)
{
    bool value = base::Prefs(domain).getBool(key, fallback);
    auto* control = add<Switch>(value);
    control->onChange = [this, control, domain, key](bool on) {
        if (!base::Prefs(domain).set(key, on)) {
            control->setOn(!on);
            result(false);
        }
    };
    field(title, control, 46);
}
void Pane::options(const string& title, const string& domain, const char* key, const Names& names,
                   const Names& values, const char* fallback)
{
    auto saved = base::Prefs(domain).get(key, fallback);
    int selected = 0;
    for (int i = 0; i < int(values.size()); i++)
        if (values[i] == saved) selected = i;
    auto* combo = add<ComboBox>(names, selected, [this, domain, key, values](int i) {
        if (i >= 0 && i < int(values.size())) result(base::Prefs(domain).set(key, values[i]));
    });
    field(title, combo, 174);
}
void Pane::level(const string& title, const string& domain, const char* key, double from, double to,
                 double step, double fallback, bool integer)
{
    auto* bar = add<Slider>(from, to, base::Prefs(domain).getDouble(key, fallback));
    bar->step = step;
    bar->onCommit = [this, domain, key, integer](double value) {
        result(integer ? base::Prefs(domain).set(key, int(value)) : base::Prefs(domain).set(key, value));
    };
    field(title, bar, 184);
}
Pane::Pane(int index, Window* w) : page(index), host(w)
{
    switch (page) {
    case 0: appearance(); break;
    case 1: desktop(); break;
    case 2: input(); break;
    case 3: sound(); break;
    case 4: network(); break;
    case 5: account(); break;
    case 6: systemInfo(); break;
    }
}
void Pane::arrange()
{
    float space = bounds().w - 68;
    for (auto& e : entries) {
        if (!e.control) continue;
        float width = e.title.empty() ? space : e.width < 0 ? space - 148 : std::min(e.width, space * .54f);
        float h = e.title.empty() ? e.h - 16 : 30;
        e.control->setFrame({bounds().w - 34 - width, e.y + (e.h - h) / 2, width, h});
    }
}
void Pane::paint(Painter& p)
{
    auto& t = theme();
    auto& tab = categories[page];
    float width = bounds().w;
    p.fill(bounds(), t.window);
    p.fill({20, 17, 44, 44}, 14, t.accent);
    p.icon("symbols/" + string(tab.icon), {30, 27, 24, 24}, t.onAccent);
    p.text(tab.title, {78, 13, width - 96, 30}, {20, Weight::Bold}, t.text);
    p.text(tab.hint, {78, 41, width - 96, 21}, t.body, t.textSecondary);
    for (auto& e : entries) {
        Rect box{19, e.y, width - 38, e.h};
        if (!p.visible(box)) continue;
        if (!e.control) {
            p.text(e.title, box.inset({7, 0}), {14, Weight::SemiBold}, t.textSecondary);
            continue;
        }
        p.fill(box, 13, t.card);
        p.stroke(box, 13, 1, t.separator);
        if (e.title.empty()) continue;
        Rect text{box.x + 15, box.y, e.control->frame().x - box.x - 24, e.h};
        if (!e.hint.empty()) {
            text.h = 24;
            text.y = box.center().y - 21;
            p.text(e.hint, text.offset(0, 20), t.caption, t.textSecondary);
        }
        p.text(e.title, text, {14, Weight::Medium}, t.text);
    }
}

class Settings final : public View
{
    static constexpr float sidebarWidth = 212;
    Window* host;
    ListView* sidebar;
    ScrollView* scroll;
    int page = -1;

public:
    explicit Settings(Window* w) : host(w)
    {
        w->setSidebarWidth(sidebarWidth);
        sidebar = add<ListView>();
        sidebar->sidebar = true;
        sidebar->rowHeight = 40;
        sidebar->iconSize = 19;
        vector<ListItem> rows;
        for (auto& cat : categories)
            rows.push_back({.title = cat.title, .icon = Icon("symbols/" + string(cat.icon))});
        sidebar->setItems(rows);
        scroll = add<ScrollView>();
        sidebar->onSelect = [this] {
            int i = sidebar->current();
            if (i >= 0 && i < count && page != i) select(i);
        };
        auto refresh = [this] { if (page >= 0) select(page); };
        w->toolbarRight()->add<Button>(Icon("symbols/refresh"), "Оновити", refresh);
        w->addShortcut("F5", refresh);
        w->addShortcut("Ctrl+Tab", [this] { select((page + 1) % count); });
        w->addShortcut("Ctrl+Shift+Tab", [this] { select((page + count - 1) % count); });
    }
    void select(int index)
    {
        page = index;
        if (sidebar->current() != index || sidebar->selected().empty()) sidebar->select(index);
        sidebar->scrollToItem(index);
        scroll->setContent<Pane>(page, host);
        relayout();
        invalidate();
    }
    void arrange() override
    {
        auto b = bounds();
        sidebar->setFrame({9, 14, sidebarWidth - 18, b.h - 28});
        scroll->setFrame({sidebarWidth, 0, b.w - sidebarWidth, b.h});
    }
};
}

int main(int argc, char** argv)
{
    using namespace settings;
    Application app("settings", argc, argv);
    auto area = app.workArea();
    auto* w = Window::create({.title = "Параметри",
                              .size = {std::min(832.f, area.w - 48), std::min(588.f, area.h - 42)},
                              .minSize = {640, 376}, .style = WindowStyle::Unified, .autosave = "settings"});
    auto* root = w->setContent<Settings>(w);
    app.onOpen = [w, root](const Names& paths) {
        int tab = 0;
        if (!paths.empty())
            for (int i = 0; i < count; i++)
                if (paths.front() == "settings://" + string(categories[i].id)) tab = i;
        root->select(tab);
        w->show();
        w->activate();
    };
    app.onLaunch = [&app] { app.onOpen({}); };
    app.onActivate = [w] { w->activate(); };
    return app.run();
}
