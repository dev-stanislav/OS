#include <unistd.h>

#include "kit.h"


struct MenuFixture {
    Window* w;
    Probe* view;
    std::string log;
    int closed = 0;
    MenuFixture()
    {
        ui::begin();
        w = window({400, 300});
        view = w->setContent<Probe>();
        w->show();
        ui::advance(0);
    }
    Menu menu()
    {
        Menu m;
        m.items.push_back(MenuItem("Open", [this] { log += "o"; }, "Ctrl+O"));
        m.items.push_back(MenuItem("Save", [this] { log += "s"; }, "Ctrl+S"));
        m.items.push_back(MenuItem::line());
        MenuItem off("Disabled", [this] { log += "X"; });
        off.enabled = false;
        m.items.push_back(off);
        m.items.push_back(MenuItem("Export", {MenuItem("As PDF", [this] { log += "p"; }), MenuItem("As text", [this] { log += "t"; })}));
        m.items.push_back(MenuItem("Select all", [this] { log += "a"; }));
        return m;
    }
    void open() { menu().popup(view, {20, 20}, [this] { closed++; }); ui::advance(0); }
};

TEST(menu_keyboard)
{
    MenuFixture f;
    f.open();
    EQUAL(ui::popups().size(), 1u);
    ui::key("Down");
    ui::key("Down");
    ui::key("Enter");
    ui::advance(200);
    EQUAL(f.log, std::string("s"));
    EQUAL(f.closed, 1);
    EQUAL(ui::popups().size(), 0u);
    // Up from nothing starts at the end; separators and disabled rows are skipped.
    f.open();
    ui::key("Up");
    ui::key("Up");
    ui::key("Right");
    EQUAL(ui::popups().size(), 2u);
    picture(ui::popups()[0], "menu");
    ui::key("Down");
    ui::key("Enter");
    ui::advance(200);
    EQUAL(f.log, std::string("st"));
    EQUAL(ui::popups().size(), 0u);
    // Left closes the submenu, Escape the rest.
    f.open();
    ui::key("Up");
    ui::key("Up");
    ui::key("Right");
    ui::key("Left");
    EQUAL(ui::popups().size(), 1u);
    ui::key("Escape");
    EQUAL(ui::popups().size(), 0u);
    EQUAL(f.closed, 3);
    // Typing selects.
    f.open();
    ui::type("sel");
    ui::key("Enter");
    ui::advance(200);
    EQUAL(f.log, std::string("sta"));
}

TEST(menu_mouse)
{
    MenuFixture f;
    f.open();
    Window* m = ui::popups().at(0);
    ui::click(m, {40, 5 + 13});
    ui::advance(200);
    EQUAL(f.log, std::string("o"));
    // A disabled row does nothing and keeps the menu open.
    f.open();
    m = ui::popups().at(0);
    ui::click(m, {40, 5 + 26 + 26 + 11 + 13});
    ui::advance(200);
    EQUAL(f.log, std::string("o"));
    EQUAL(ui::popups().size(), 1u);
    // Hovering opens the submenu; the way to it may cross other rows.
    ui::moveTo(m, {40, 5 + 78 + 11 + 13});
    ui::advance(400);
    EQUAL(ui::popups().size(), 2u);
    ui::moveTo(m, {70, 5 + 78 + 11 + 28});
    ui::advance(100);
    EQUAL(ui::popups().size(), 2u);
    // Staying there closes it.
    ui::advance(500);
    EQUAL(ui::popups().size(), 1u);
    // Outside: closed without an action.
    ui::click(m, {-15, 150});
    ui::advance(200);
    EQUAL(ui::popups().size(), 0u);
    EQUAL(f.log, std::string("o"));
    EQUAL(f.closed, 2);
}

TEST(menu_survives_its_window)
{
    MenuFixture f;
    f.open();
    f.w->destroy();
    ui::advance(300);
    EQUAL(allWindows().size(), 0u);
    CHECK(!menus::active());
    // An action that destroys the window.
    MenuFixture g;
    Menu m;
    m.items.push_back(MenuItem("Close", [&] { g.w->destroy(); }));
    m.popup(g.view, {5, 5});
    ui::key("Down");
    ui::key("Enter");
    ui::advance(300);
    EQUAL(allWindows().size(), 0u);
}

TEST(long_menu_scrolls)
{
    MenuFixture f;
    Menu m;
    int chosen = -1;
    for (int i = 0; i < 100; i++) m.items.push_back(MenuItem("Item " + std::to_string(i), [&, i] { chosen = i; }));
    m.popup(f.view, {5, 5});
    ui::advance(0);
    Window* p = ui::popups().at(0);
    CHECK(p->size().h <= 800);
    picture(p, "menu-long");
    ui::key("End");
    picture(p, "menu-long-end");
    ui::key("Enter");
    ui::advance(300);
    EQUAL(chosen, 99);
}

TEST(popover)
{
    MenuFixture f;
    int closed = 0;
    auto content = std::make_unique<Probe>(Size{120, 60});
    Window* p = Popover::show(f.view, std::move(content), {}, [&] { closed++; });
    ui::advance(0);
    CHECK(p);
    EQUAL(ui::popups().size(), 1u);
    ui::key("Escape");
    ui::advance(300);
    EQUAL(ui::popups().size(), 0u);
    EQUAL(closed, 1);
}

TEST(alerts)
{
    ui::begin();
    auto* w = window({500, 300});
    w->show();
    int answer = -1;
    bool dontAsk = false;
    AlertOptions o;
    o.title = "Save changes to \"Notes.txt\"?";
    o.message = "Your changes are lost when you do not save them.";
    o.kind = AlertOptions::Question;
    o.buttons = {"Do not save", "Cancel", "Save"};
    o.cancel = 1;
    o.checkbox = "Do not ask again";
    showAlert(w, o, [&](int b, bool c) { answer = b; dontAsk = c; });
    ui::advance(0);
    EQUAL(allWindows().size(), 2u);
    Window* a = ui::keyWindow();
    CHECK(a != w);
    picture(a, "alert");
    ui::click(find<Checkbox>(a->content(), "checkbox"));
    ui::key("Enter");
    ui::advance(300);
    EQUAL(answer, 2);
    CHECK(dontAsk);
    showAlert(w, o, [&](int b, bool) { answer = b; });
    ui::key("Escape");
    ui::advance(300);
    EQUAL(answer, 1);
    // Dangerous: Enter must not do it.
    o.destructive = true;
    o.buttons = {"Cancel", "Delete"};
    o.cancel = 0;
    o.kind = AlertOptions::Warning;
    o.checkbox = "";
    showAlert(w, o, [&](int b, bool) { answer = b; });
    ui::advance(0);
    picture(ui::keyWindow(), "alert-danger");
    ui::key("Enter");
    ui::advance(300);
    EQUAL(answer, 0);
    // The parent goes away: no callback into it.
    answer = -5;
    showAlert(w, o, [&](int b, bool) { answer = b; });
    w->destroy();
    ui::advance(300);
    EQUAL(answer, -5);
    EQUAL(allWindows().size(), 0u);
}

TEST(ask_text)
{
    ui::begin();
    auto* w = window({500, 300});
    w->show();
    bool ok = false;
    std::string text;
    auto done = [&](bool o, const std::string& t) { ok = o; text = t; };
    askText(w, "Rename", "New name:", "old", done);
    ui::advance(0);
    picture(ui::keyWindow(), "ask");
    ui::type("new name");                       // replaces the selected old text
    ui::key("Enter");
    ui::advance(300);
    CHECK(ok);
    EQUAL(text, std::string("new name"));
    askText(w, "Rename", "New name:", "old", done);
    ui::key("Escape");
    ui::advance(300);
    CHECK(!ok);
}

// Waits for background work of the file panels.
static void settle()
{
    for (int i = 0; i < 30; i++) {
        EventLoop::get().iterate(5);
        ui::advance(10);
    }
}
TEST(file_panels)
{
    ui::begin();
    std::string dir = testRoot() + "/Users/test/Documents/panel";
    (void)!system(("rm -rf \"" + dir + "\"").c_str());
    base::makeDirs(dir + "/Sub");
    for (const char* f : {"a.txt", "b.TXT", "c.png", "item10.txt", "item2.txt"}) base::writeFile(dir + "/" + f, "data");
    auto* w = window({500, 300});
    w->show();
    std::vector<std::string> got;
    int calls = 0;
    auto done = [&](const std::vector<std::string>& p) { got = p; calls++; };
    FileDialogOptions o;
    o.directory = dir;
    o.extensions = {"txt"};
    o.multiple = true;
    showFileDialog(w, o, done);
    settle();
    Window* p = ui::keyWindow();
    picture(p, "open-panel");
    auto* files = find<TableView>(p->content(), "files");
    EQUAL(files->count(), 5);                   // the folder and four text files
    EQUAL(files->text(3, 0), std::string("item2.txt"));
    auto* ok = find<Button>(p->content(), "ok");
    CHECK(!ok->enabled());
    files->select(1);
    if (files->onSelect) files->onSelect();
    CHECK(ok->enabled());
    ui::click(ok);
    ui::advance(300);
    EQUAL(calls, 1);
    CHECK((got == std::vector<std::string>{dir + "/a.txt"}));
    // Entering a folder and coming back.
    showFileDialog(w, o, done);
    settle();
    p = ui::keyWindow();
    files = find<TableView>(p->content(), "files");
    files->onActivate(0);
    settle();
    EQUAL(files->count(), 0);
    ui::click(find<Button>(p->content(), "back"));
    settle();
    EQUAL(files->count(), 5);
    ui::key("Escape");
    ui::advance(300);
    EQUAL(calls, 2);
    CHECK(got.empty());
    // Saving: extension added, existing files ask first.
    o.save = true;
    o.multiple = false;
    o.name = "a";
    showFileDialog(w, o, done);
    settle();
    p = ui::keyWindow();
    picture(p, "save-panel");
    ui::click(find<Button>(p->content(), "ok"));
    ui::advance(0);
    Window* alert = ui::keyWindow();
    CHECK(alert != p);
    ui::key("Escape");
    ui::advance(300);
    EQUAL(calls, 2);
    ui::click(find<Button>(p->content(), "ok"));
    ui::advance(0);
    ui::click(find<Button>(ui::keyWindow()->content(), "button1"));
    ui::advance(300);
    EQUAL(calls, 3);
    CHECK((got == std::vector<std::string>{dir + "/a.txt"}));
    // Closing the parent while the directory is still being read.
    showFileDialog(w, o, done);
    w->destroy();
    settle();
    EQUAL(allWindows().size(), 0u);
}

TEST(color_picker)
{
    ui::begin();
    Color got = 0;
    showColorPicker(nullptr, 0xff336699u, [&](Color c) { got = c; });
    ui::advance(0);
    Window* w = ui::keyWindow();
    picture(w, "color-picker");
    auto* hex = find<TextField>(w->content(), "hex");
    EQUAL(hex->text(), std::string("#336699"));
    hex->focus();
    hex->selectAll();
    ui::type("#ff0000");
    EQUAL(got, 0xffff0000u);
    find<View>(w->content(), "shade")->focus();
    ui::key("Down");
    CHECK(got != 0xffff0000u && (got & 0xffff) == 0);
    find<View>(w->content(), "hue")->focus();
    ui::key("Right");
    CHECK((got & 0xff00) != 0);
    w->destroy();
}

TEST(about)
{
    ui::begin();
    showAbout(nullptr);
    ui::advance(0);
    picture(ui::keyWindow(), "about");
    showAbout(nullptr);
    EQUAL(allWindows().size(), 1u);
}

TEST(title_bar)
{
    for (bool dark : {false, true}) {
        ui::begin({.dark = dark});
        auto* w = window({520, 220}, WindowStyle::Standard);
        w->setTitle("Document");
        w->setContent<VStack>(8.0f, Insets(20))->add<Label>("Content");
        w->show();
        std::string end = dark ? "-dark" : "-light";
        picture(w, "titlebar" + end);
        ui::moveTo(w, {22, 19});
        ui::advance(200);
        picture(w, "titlebar-hover" + end);
        auto* other = window({100, 100});
        other->show();
        ui::moveTo(w, {200, 150});
        ui::advance(300);
        picture(w, "titlebar-inactive" + end);
        CHECK(!w->isActive());
    }
}

// All windows of one application switch together, at every scale.
static std::unique_ptr<View> sampleContent()
{
    auto all = std::make_unique<HStack>(0.0f);
    all->align = Align::Stretch;
    auto* side = all->add<ListView>();
    side->sidebar = true;
    side->layout.width = 184;
    std::vector<ListItem> items;
    const char* names[] = {"Overview", "Documents", "Pictures", "Music"};
    const char* icons[] = {"symbols/home", "symbols/documents", "symbols/pictures", "symbols/music"};
    for (int i = 0; i < 4; i++) {
        ListItem item;
        item.title = names[i];
        item.icon = icons[i];
        items.push_back(item);
    }
    side->setItems(items);
    side->select(0);
    auto* page = all->add<VStack>(14.0f, Insets(20));
    page->layout.grow = 1;
    page->add<Label>("Overview", theme().title);
    page->add<Label>("Every control follows the theme, the accent colour, the text size and the scale of the screen.")->wrap = true;
    auto* card = page->add<Card>("Appearance", "Changes apply at once.");
    card->row<Switch>("Reduce motion", true);
    card->row<Slider>("Volume", 0.0, 100.0, 40.0);
    card->row<ComboBox>("Language", std::vector<std::string>{"English", "Deutsch"});
    auto* row = page->add<HStack>(8.0f);
    row->justify = Align::End;
    row->add<Button>("Cancel");
    row->add<Button>("Apply", nullptr, ButtonStyle::Primary)->name = "apply";
    return all;
}
TEST(sample_window_scales)
{
    for (bool dark : {false, true})
        for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            ui::begin({.dark = dark, .scale = scale});
            auto* w = window({640, 420}, WindowStyle::Unified);
            w->setTitle("Sample");
            w->setSidebarWidth(184);
            w->setContentView(sampleContent());
            w->show();
            picture(w, base::format("sample-%s-%d", dark ? "dark" : "light", static_cast<int>(scale * 100)));
            EQUAL(w->snapshot().width(), static_cast<int>(640 * scale));
        }
    for (const char* accent : {"cobalt", "iris", "rose", "ember", "honey", "moss"}) {
        ui::begin({.accent = accent});
        auto* w = window({640, 420}, WindowStyle::Unified);
        w->setTitle("Sample");
        w->setSidebarWidth(184);
        w->setContentView(sampleContent());
        w->show();
        picture(w, std::string("accent-") + accent);
    }
    for (int i = 0; i < 2; i++) {
        ui::begin({.dark = i == 1, .highContrast = true, .textScale = 1.3f});
        auto* w = window({760, 560}, WindowStyle::Unified);
        w->setTitle("Sample");
        w->setSidebarWidth(184);
        w->setContentView(sampleContent());
        w->show();
        ui::key("Tab");
        ui::key("Tab");
        picture(w, i ? "contrast-dark" : "contrast-light");
    }
}
TEST(toolbar_window)
{
    for (bool dark : {false, true}) {
        ui::begin({.dark = dark});
        auto* w = window({760, 460}, WindowStyle::Unified);
        w->setTitle("Projects");
        w->setSidebarWidth(184);
        auto* back = w->toolbarLeft()->add<Button>("symbols/chevron-left", "Back", nullptr);
        w->toolbarLeft()->add<Button>("symbols/chevron-right", "Forward", nullptr)->setEnabled(false);
        w->toolbarRight()->add<SegmentedControl>(std::vector<SegmentedControl::Segment>{{"", "symbols/view-icons", "Icons"}, {"", "symbols/view-list", "List"}}, 1);
        auto* search = w->toolbarRight()->add<TextField>("", "Search");
        search->toolbar = true;
        search->icon = "symbols/search";
        search->layout.width = 180;
        w->setContentView(sampleContent());
        w->show();
        ui::advance(0);
        CHECK(back->frameInWindow().x > 80);
        ui::moveTo(w, back->frameInWindow().center());
        ui::advance(200);
        picture(w, dark ? "toolbar-dark" : "toolbar-light");
        auto box = std::make_unique<VStack>(10.0f, Insets(16));
        box->add<Label>("Popover", theme().bodyStrong);
        box->add<Checkbox>("Show hidden files", true);
        Window* p = Popover::show(back, std::move(box));
        picture(p, dark ? "popover-dark" : "popover-light");
        // The bar moves the window; its controls do not.
        ui::key("Escape");
        // Too narrow for everything: nothing overlaps the window buttons.
        w->d->setSize({420, 300});
        ui::advance(0);
        picture(w, dark ? "toolbar-narrow-dark" : "toolbar-narrow-light");
        CHECK(back->frameInWindow().x > 80);
    }
}
