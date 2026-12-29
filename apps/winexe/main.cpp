#include "app.h"

namespace winexe
{
namespace
{
struct Example {
    const char* file;
    const char* title;
    const char* icon;
    Color color;
    const char* arch;
};

constexpr Example examples[] = {
    {"Notes.exe", "Notes", "symbols/file-text", 0xff299f92, "x64"},
    {"Tasks32.exe", "Task list", "symbols/list-check", 0xff7554dd, "x86"},
    {"Counter.exe", "Counter", "symbols/plus-circle", 0xff3279e9, "x64"},
    {"Stopwatch32.exe", "Stopwatch", "symbols/timer", 0xffed872d, "x86"},
    {"Convert.exe", "Temperature", "symbols/refresh", 0xff1aaa91, "x64"},
    {"Welcome32.exe", "Unicode dialog", "symbols/language", 0xff9654db, "x86"},
    {"Hello32.exe", "Console", "symbols/terminal", 0xff455b7a, "x86"},
    {"Echo64.exe", "Keyboard input", "symbols/keyboard", 0xffda5988, "x64"},
};

class Tile final : public View
{
public:
    Tile(string file, const Example* meta) : path(std::move(file)), example(meta)
    {
        focusable = true;
        name = example ? tr(example->title) : base::pathStem(path);
        tooltip = path;
    }
    void paint(Painter& p) override
    {
        Rect r = bounds();
        const auto& t = theme();
        Color color = example ? example->color : t.accent;
        p.shadow(r, 14, 5, 2, t.dark ? 0x23000000 : 0x0b2a456a);
        p.fill(r, 14, pressed ? t.controlPressed : hovered() ? t.controlHover : t.card);
        p.stroke(r, 14, 1, hovered() ? t.accent : t.separator);
        float middle = r.h / 2;
        if (example) {
            p.fill({15, middle - 21, 42, 42}, 12, color);
            p.icon(example->icon, {24, middle - 12, 24, 24}, 0xffffffff);
        } else p.icon("apps/winexe", {10, middle - 26, 52, 52});
        p.text(name, {69, middle - 22, r.w - 114, 23}, {15, Weight::SemiBold}, t.text);
        string secondary = base::pathName(path);
        if (example) secondary += "  ·  " + string(example->arch);
        p.text(secondary, {69, middle + 2, r.w - 114, 19}, {12}, t.textSecondary);
        p.circle({r.w - 25, middle}, 13, hovered() ? t.accent : t.rowHover);
        p.icon("symbols/play-filled", {r.w - 30, middle - 6, 12, 12}, hovered() ? t.onAccent : t.accentText);
        if (focusRingVisible()) p.focusRing(r, 14);
    }
    bool mouseDown(const MouseEvent& e) override
    {
        pressed = e.button == 1;
        invalidate();
        return pressed;
    }
    void mouseUp(const MouseEvent& e) override
    {
        bool open = pressed && bounds().contains(e.pos);
        pressed = false;
        invalidate();
        if (open) launch(path);
    }
    void mouseEnter() override { invalidate(); }
    void mouseLeave() override { invalidate(); }
    bool keyDown(const KeyEvent& e) override
    {
        if (!e.is(KEY_ENTER) && !e.is(KEY_SPACE)) return false;
        launch(path);
        return true;
    }
    string accessibleText() const override { return name; }
    const char* role() const override { return "button"; }

private:
    string path;
    const Example* example;
    bool pressed = false;
};

class Grid final : public View
{
public:
    void load(bool mine)
    {
        removeAll();
        if (mine) {
            for (auto& file : wincompat::programs(wincompat::importsFolder())) add<Tile>(file, nullptr);
        } else {
            for (const auto& item : examples) {
                string file = base::pathJoin(wincompat::examplesFolder, item.file);
                if (base::exists(file)) add<Tile>(file, &item);
            }
        }
        empty = children().empty();
        if (empty) {
            add<EmptyState>(Icon("apps/winexe"), tr("No EXE files here"),
                            mine ? tr("Copy EXE files to Downloads/Windows or open one from another folder.") :
                                   tr("Open a Windows program to get started."),
                            tr("Open EXE…"), [this] { browse(window()); });
        }
        relayout();
        invalidate();
    }
    Size measure(Size available) override
    {
        return {available.w, empty ? 230.f : 84.f * ((children().size() + 1) / 2) + 6};
    }
    void arrange() override
    {
        if (empty) {
            if (!children().empty()) children()[0]->setFrame(bounds());
            return;
        }
        float width = (bounds().w - 60) / 2;
        unsigned i = 0;
        for (const auto& tile : children()) {
            tile->setFrame({23 + (i & 1) * (width + 14), 6 + (i / 2) * 84.f, width, 73});
            ++i;
        }
    }
private:
    bool empty = false;
};

class Library final : public View
{
public:
    explicit Library(Window* host) : host(host)
    {
        open = add<Button>(tr("Open EXE…"), [this] { browse(this->host); }, ButtonStyle::Primary);
        open->setIcon("symbols/folder-open");
        tabs = add<SegmentedControl>(vector<SegmentedControl::Segment>{{tr("Examples")}, {tr("My EXEs")}}, 0,
                                     [this](int) { reload(); });
        files = add<Button>(tr("Show in Files"), [this] {
            string folder = tabs->selected() ? wincompat::importsFolder() : wincompat::examplesFolder;
            if (tabs->selected()) base::makeDirs(folder);
            auto result = base::openPath(folder);
            if (!result.ok) showAlert(this->host, {tr("Could not open folder"), result.error, {tr("OK")}});
        }, ButtonStyle::Link);
        files->setIcon("symbols/folder");
        info = add<Button>(Icon("symbols/info"), tr("Compatibility"), [this] { showInfo(this->host); });
        scroll = add<ScrollView>();
        grid = scroll->setContent<Grid>();
        reload();
        host->onActivate = [this] { if (tabs->selected()) reload(); };
        host->addShortcut("Ctrl+O", [this] { browse(this->host); });
        host->addShortcut("Ctrl+R", [this] { reload(); });
    }
    void reload()
    {
        grid->load(tabs->selected() != 0);
        scroll->scrollTo({});
    }
    void arrange() override
    {
        auto r = bounds();
        open->setFrame({r.w - 189, 45, 150, 34});
        tabs->setFrame({23, 134, 246, 30});
        files->setFrame({r.w - 231, 134, 210, 30});
        scroll->setFrame({0, 176, r.w, r.h - 220});
        info->setFrame({r.w - 48, r.h - 37, 28, 28});
    }
    void paint(Painter& p) override
    {
        auto r = bounds();
        const auto& t = theme();
        p.fill(r, t.dark ? t.window : 0xfff5f7fb);
        Rect banner{22, 15, r.w - 44, 95};
        p.gradient(banner, 19, t.dark ? 0xff253852 : 0xffdcefff, t.dark ? 0xff29304a : 0xffe5e7ff);
        p.stroke(banner, 19, 1, t.dark ? 0x30ffffff : 0x14506fb5);
        p.icon("apps/winexe", {35, 26, 73, 73});
        p.text(tr("Windows programs"), {122, 34, r.w - 320, 32}, {22, Weight::Bold}, t.text);
        p.text("PE32  ·  PE32+     /     x86  ·  x64", {123, 67, r.w - 322, 21}, {13, Weight::Medium}, t.textSecondary);
        p.hline(22, r.h - 44, r.w - 44, t.separator);
        p.text(tr("Supports a subset of Win32. Some apps require Windows."),
               {24, r.h - 39, r.w - 74, 31}, {12}, t.textSecondary);
    }
private:
    Window* host;
    Button *open, *files, *info;
    SegmentedControl* tabs;
    ScrollView* scroll;
    Grid* grid;
};
}

void browse(Window* host)
{
    string folder = wincompat::importsFolder();
    if (!base::isDirectory(folder)) folder = base::userDir("Downloads");
    if (!base::isDirectory(folder)) folder = base::homeDir();
    showFileDialog(host, {.title = tr("Open EXE…"), .directory = folder, .extensions = {"exe"}},
                   [](const vector<string>& files) { if (!files.empty()) launch(files[0]); });
}

void showInfo(Window* host)
{
    string text = tr("Simple Windows x86 and x64 programs can use the console, dialogs, controls and basic drawing.");
    text += "\n\n";
    text += tr("Each EXE has 4 MiB of private storage. No .NET, DirectX, drivers, installers, external DLLs or network.");
    text += "\n\n";
    text += tr("Open an EXE in Files, or press Win+R and type Counter.exe. For the console, try winrun Hello32.exe.");
    showAlert(host, {tr("Compatibility"), text, {tr("OK")}});
}

void showLibrary()
{
    auto area = Application::get().workArea();
    auto* w = Window::create({.title = tr("Windows Programs"), .size = {std::min(744.f, area.w - 28),
                              std::min(610.f, area.h - 20)}, .minSize = {584, 400}});
    w->setContent<Library>(w);
    w->show();
}
}

int main(int argc, char** argv)
{
    using namespace winexe;
    Application app("winexe", argc, argv);
    base::loadTranslations(app.resource("uk.lang"));
    app.onLaunch = showLibrary;
    app.onOpen = [](const vector<string>& paths) {
        for (const auto& path : paths) {
            launch(path);
            break;
        }
    };
    app.onHelp = [&app] { showInfo(app.activeWindow()); };
    app.setMenus({{tr("File"), vector<MenuItem>{
        {tr("Open EXE…"), [&app] { browse(app.activeWindow()); }, "Ctrl+O"},
        {tr("Windows Programs"), showLibrary, "Ctrl+N"},
        {tr("Compatibility"), [&app] { showInfo(app.activeWindow()); }},
    }}});
    return app.run();
}
