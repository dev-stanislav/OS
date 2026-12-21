// The code of docs/MINIKIT.md, compiled and run.  The last test checks that both
// are the same.
#include "kit.h"

int helloMain(int argc, char** argv)
{
    mk::Application app("hello", argc, argv);
    app.onLaunch = [] {
        auto* window = mk::Window::create({.title = "Hello", .size = {320, 160}});
        auto* column = window->setContent<mk::VStack>(12, mk::Insets(20));
        auto* label = column->add<mk::Label>("Hello, MiniOS!");
        column->add<mk::Button>("Greet", [label] { label->setText("Nice to meet you."); });
        window->show();
    };
    return app.run();
}

class Dial : public mk::View {
public:
    float value = 0.3f;
    std::function<void(float)> onChange;

    Dial() { focusable = true; }
    mk::Size measure(mk::Size) override { return {160, 28}; }
    void paint(mk::Painter& p) override
    {
        const mk::Theme& t = mk::theme();
        mk::Rect r = bounds().inset(2);
        p.fill(r, t.radius, t.control);
        p.fill({r.x, r.y, r.w * value, r.h}, t.radius, t.accent);
        p.stroke(r, t.radius, 1, hovered() ? t.separatorStrong : t.separator);
        if (focusRingVisible()) p.focusRing(r, t.radius);
    }
    bool mouseDown(const mk::MouseEvent& e) override { mouseDrag(e); return true; }
    void mouseDrag(const mk::MouseEvent& e) override { set(e.pos.x / bounds().w); }
    void mouseEnter() override { invalidate(); }
    void mouseLeave() override { invalidate(); }
    bool keyDown(const mk::KeyEvent& e) override
    {
        if (e.code == KEY_LEFT) set(value - 0.1f);
        else if (e.code == KEY_RIGHT) set(value + 0.1f);
        else return false;              // somebody else may want the key
        return true;
    }
private:
    void set(float v)
    {
        value = std::clamp(v, 0.0f, 1.0f);
        invalidate();
        if (onChange) onChange(value);
    }
};

std::unique_ptr<mk::View> searchBar(std::function<void(const std::string&)> search)
{
    auto row = std::make_unique<mk::HStack>(8, mk::Insets(12));
    auto* field = row->add<mk::TextField>("", "Search");
    field->icon = "symbols/search";
    field->layout.grow = 1;                     // takes what the button leaves
    field->onSubmit = search;
    auto* go = row->add<mk::Button>("Go", [field, search] { search(field->text()); });
    go->layout.minWidth = 64;
    return row;
}

void installMenus(mk::Application& app, std::function<void()> save, bool* wrap)
{
    app.onSettings = [] { /* show the settings window */ };
    app.setMenus({
        mk::MenuItem("File", {
            mk::MenuItem("Save", save, "Ctrl+S", "symbols/save"),
        }),
        mk::MenuItem("Edit", mk::standardEditItems()),
        mk::MenuItem("View", {
            mk::MenuItem("Wrap lines", [wrap] { *wrap = !*wrap; }).checkIf([wrap] { return *wrap; }),
        }),
    });
}

void addContextMenu(mk::View* view, std::function<void()> remove)
{
    view->contextMenu = [remove] {
        return mk::Menu({mk::MenuItem("Remove", remove, "Delete", "symbols/trash")});
    };
}

void confirmDelete(mk::Window* window, const std::string& name, std::function<void()> remove)
{
    mk::AlertOptions o;
    o.title = "Delete \"" + name + "\"?";
    o.message = "This cannot be undone.";
    o.kind = mk::AlertOptions::Warning;
    o.buttons = {"Cancel", "Delete"};           // the last one is the main action
    o.cancel = 0;
    o.destructive = true;                       // red, and Enter does not press it
    mk::showAlert(window, o, [remove](int button, bool) { if (button == 1) remove(); });
}

void countLines(const std::string& path, mk::Label* result)
{
    auto lines = std::make_shared<long>(0);
    mk::runAsync([=] {                          // on a worker thread
        std::string text;
        if (base::readFile(path, &text)) *lines = std::count(text.begin(), text.end(), '\n');
    }, [=] {                                    // back on the main thread
        result->setText(std::to_string(*lines) + " lines");
    });
}

void fadeIn(mk::View* view)
{
    view->setOpacity(0);
    mk::animate(view, 200, mk::Easing::EaseOut,
                [view](float t) { view->setOpacity(t); });
}

class DropZone : public mk::View {
public:
    std::vector<std::string> files;
    mk::Size measure(mk::Size) override { return {200, 80}; }
    int dragOver(const mk::DragEvent& e) override
    {
        return e.data->has("text/uri-list") ? mk::DropCopy : mk::DropNone;
    }
    int dropped(const mk::DragEvent& e) override
    {
        files = e.data->filePaths();
        return files.empty() ? mk::DropNone : mk::DropCopy;
    }
};

void testSearch()
{
    std::string asked;
    mk::testing::begin();
    auto* w = mk::Window::create({.title = "T", .size = {300, 200}});
    w->setContentView(searchBar([&](const std::string& s) { asked = s; }));
    w->show();
    mk::testing::key("Tab");
    mk::testing::type("moon");
    mk::testing::key("Enter");
    CHECK(asked == "moon");
}

TEST(guide_dial)
{
    ui::begin();
    auto* w = window({200, 60});
    auto* dial = w->setContent<Dial>();
    float told = 0;
    dial->onChange = [&](float v) { told = v; };
    w->show();
    ui::click(w, {100, 30});
    EQUAL(told, 0.5f);
    ui::key("Right");
    EQUAL(told, 0.6f);
    ui::click(w, {400, 30});
    EQUAL(told, 0.6f);
}
TEST(guide_search) { testSearch(); }
TEST(guide_dialog_and_menu)
{
    ui::begin();
    auto* w = window({400, 300});
    auto* zone = w->setContent<DropZone>();
    w->show();
    int removed = 0;
    confirmDelete(w, "a.txt", [&] { removed++; });
    ui::key("Enter");                           // Cancel
    ui::advance(300);
    EQUAL(removed, 0);
    confirmDelete(w, "a.txt", [&] { removed++; });
    ui::advance(0);
    ui::click(find<Button>(ui::keyWindow()->content(), "button1"));
    ui::advance(300);
    EQUAL(removed, 1);
    addContextMenu(zone, [&] { removed++; });
    ui::click(w, {50, 50}, 2);
    EQUAL(ui::popups().size(), 1u);
    ui::key("Down");
    ui::key("Enter");
    ui::advance(300);
    EQUAL(removed, 2);
    EQUAL(ui::dropOn(w, {10, 10}, DataBundle::files({"/a"})), static_cast<int>(DropCopy));
    EQUAL(zone->files.size(), 1u);
    fadeIn(zone);
    ui::advance(1000);
    EQUAL(zone->opacity(), 1.0f);
}
TEST(guide_async)
{
    ui::begin();
    auto* w = window({100, 40});
    auto* label = w->setContent<Label>("");
    std::string file = testRoot() + "/Temporary/lines";
    CHECK(base::writeFile(file, "a\nb\nc\n"));
    countLines(file, label);
    for (int i = 0; i < 200 && label->text().empty(); i++) EventLoop::get().iterate(10);
    EQUAL(label->text(), std::string("3 lines"));
}
TEST(guide_is_up_to_date)
{
    (void)helloMain;                            // need a window server
    (void)installMenus;
    std::string guide, source;
    CHECK(base::readFile("docs/MINIKIT.md", &guide) && base::readFile("tests/host/minikit/guide_test.cpp", &source));
    size_t at = 0;
    int blocks = 0;
    while ((at = guide.find("```cpp\n", at)) != std::string::npos) {
        at += 7;
        size_t end = guide.find("```", at);
        std::string code = guide.substr(at, end - at);
        bool found = code.find("#include") != std::string::npos || source.find(code) != std::string::npos;
        if (!found) printf("    not in guide_test.cpp:\n%s", code.c_str());
        CHECK(found);
        blocks++;
        at = end + 3;
    }
    CHECK(blocks > 8);
}
