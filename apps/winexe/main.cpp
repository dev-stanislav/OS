#include "app.h"
#include <pcbridge/link.h>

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

bool wineAvailable()
{
    return pcbridge::Endpoint(pcbridge::Helper::Wine).port;
}

void openWine(const string& path = {})
{
    vector<string> args{"--linux=wine"};
    if (!path.empty()) args.push_back(path);
    auto result = base::launchApp("pcapps", args);
    if (!result.ok)
        showAlert(Application::get().activeWindow(), {tr("Could not open Wine"), result.error, {tr("OK")}});
}

void chooseWine(Window* host)
{
    string folder = wincompat::importsFolder();
    if (!base::isDirectory(folder)) folder = base::userDir("Downloads");
    if (!base::isDirectory(folder)) folder = base::homeDir();
    showFileDialog(host, {.title = tr("Open in Wine…"), .directory = folder, .extensions = {"exe", "msi"}},
                   [](const vector<string>& paths) { if (!paths.empty()) openWine(paths[0]); });
}

class Tile final : public View
{
public:
    Tile(string file, const Example* meta, bool installed = false)
        : path(std::move(file)), example(meta), installed(installed)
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
        } else if (base::pathExtension(path) == "zip" || base::exists(path + ".winzip")) {
            p.fill({15, middle - 21, 42, 42}, 12, 0xff8053d4);
            p.icon("symbols/package", {24, middle - 12, 24, 24}, 0xffffffff);
        } else p.icon("apps/winexe", {10, middle - 26, 52, 52});
        p.text(name, {69, middle - 22, r.w - 114, 23}, {15, Weight::SemiBold}, t.text);
        string secondary = base::pathName(path);
        if (installed) secondary = base::pathName(wincompat::packageRoot(path)) + "  ·  " + secondary;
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
    bool contextMenuAt(Point at) override
    {
        bool wine = wineAvailable();
        if (!installed && !wine) return false;
        string file = path;
        vector<MenuItem> actions{{tr("Open"), [file] { launch(file); }}};
        if (wine) actions.push_back({tr("Open in Wine"), [file] { openWine(file); }});
        actions.push_back({tr("Show in Files"), [file] { base::openPath(base::pathParent(file)); }});
        if (installed) {
            actions.push_back({tr("Uninstall package…"), [file] {
                auto title = tr("Move this whole package to Trash?");
                auto message = base::pathName(wincompat::packageRoot(file)) + "\n" +
                               tr("All programs in this package will be removed. Saved data is kept.");
                showAlert(Application::get().activeWindow(),
                          {title, message, {tr("Cancel"), tr("Uninstall")}, AlertOptions::Warning, 0, true},
                          [file](int choice, bool) {
                    if (choice != 1) return;
                    string error;
                    if (wincompat::uninstall(file, error)) showInstalled();
                    else showAlert(Application::get().activeWindow(), {tr("Could not uninstall"), error, {tr("OK")}});
                });
            }});
        }
        Menu(std::move(actions)).popup(this, at);
        return true;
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
    bool installed = false, pressed = false;
};

class Grid final : public View
{
public:
    void load(int tab)
    {
        removeAll();
        if (tab == 2) {
            for (auto& file : wincompat::installedPrograms()) add<Tile>(file, nullptr, true);
        } else if (tab == 1) {
            for (auto& file : wincompat::programs(wincompat::importsFolder(), true)) add<Tile>(file, nullptr);
        } else {
            for (const auto& item : examples) {
                string file = base::pathJoin(wincompat::examplesFolder, item.file);
                if (base::exists(file)) add<Tile>(file, &item);
            }
        }
        empty = children().empty();
        if (empty) {
            add<EmptyState>(Icon("apps/winexe"), tr("No EXE files here"),
                            tab == 2 ? tr("Open a setup EXE or game archive to install a program.") :
                            tab == 1 ? tr("Copy EXE files to Downloads/Windows or open one from another folder.") :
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
    inline static Library* current = nullptr;
    ~Library() override { if (current == this) current = nullptr; }
    Library(Window* host, int tab) : host(host)
    {
        current = this;
        open = add<Button>(tr("Open EXE…"), [this] { browse(this->host); }, ButtonStyle::Primary);
        open->setIcon("symbols/folder-open");
        vector<SegmentedControl::Segment> sections{{tr("Examples")}, {tr("My EXEs")}, {tr("Installed")}};
        tabs = add<SegmentedControl>(sections, tab, [this](int) { reload(); });
        games = add<Button>(tr("Install games"), [] {
            launch(base::pathJoin(wincompat::examplesFolder, "ArcadeSetup.exe"));
        });
        games->setIcon("symbols/game");
        games->setVisible(base::exists(base::pathJoin(wincompat::examplesFolder, "ArcadeSetup.exe")));
        files = add<Button>(tr("Show in Files"), [this] {
            string folder = tabs->selected() == 2 ? wincompat::installedFolder() :
                            tabs->selected() == 1 ? wincompat::importsFolder() : wincompat::examplesFolder;
            if (tabs->selected()) base::makeDirs(folder);
            auto result = base::openPath(folder);
            if (!result.ok) showAlert(this->host, {tr("Could not open folder"), result.error, {tr("OK")}});
        }, ButtonStyle::Link);
        files->setIcon("symbols/folder");
        if (wineAvailable()) {
            wine = add<Button>(tr("Open in Wine…"), [this] { chooseWine(this->host); });
            drive = add<Button>(tr("Wine drives"), [] { openWine(); }, ButtonStyle::Link);
            host->addShortcut("Ctrl+Shift+O", [this] { chooseWine(this->host); });
        }
        info = add<Button>(Icon("symbols/info"), tr("Compatibility"), [this] { showInfo(this->host); });
        scroll = add<ScrollView>();
        grid = scroll->setContent<Grid>();
        reload();
        host->onActivate = [this] { if (tabs->selected()) reload(); };
        host->addShortcut("Ctrl+O", [this] { browse(this->host); });
        host->addShortcut("Ctrl+R", [this] { reload(); });
    }
    void installed() { tabs->select(2); reload(); host->show(); host->activate(); }
    void reload()
    {
        grid->load(tabs->selected());
        scroll->scrollTo({});
    }
    void arrange() override
    {
        auto r = bounds();
        open->setFrame({r.w - 198, 24, 159, 34});
        games->setFrame({r.w - 198, 65, 159, 34});
        tabs->setFrame({23, 134, std::min(358.f, r.w - 258.f), 30});
        files->setFrame({r.w - 231, 134, 210, 30});
        scroll->setFrame({0, 176, r.w, r.h - 220});
        if (wine) {
            wine->setFrame({22, r.h - 37, 165, 30});
            drive->setFrame({190, r.h - 37, 116, 30});
        }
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
        if (wine)
            p.text(tr("Offline · Separate virtual disk"), {316, r.h - 39, r.w - 366, 31}, {12}, t.textSecondary);
        else
            p.text(tr("Supports a subset of Win32. Some apps require Windows."),
                   {24, r.h - 39, r.w - 74, 31}, {12}, t.textSecondary);
    }
private:
    Window* host;
    Button *open, *files, *info, *games;
    Button *wine = nullptr, *drive = nullptr;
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
    showFileDialog(host, {.title = tr("Open EXE…"), .directory = folder, .extensions = {"exe", "zip"}},
                   [](const vector<string>& files) { if (!files.empty()) launch(files[0]); });
}

void showInfo(Window* host)
{
    string text = tr("Small x86 and x64 programs can use the console, dialogs, GDI and some 2D DirectDraw features.");
    text += "\n\n";
    text += tr("Open a setup EXE or ZIP up to 32 MiB. For folders, NSIS, "
               "7z self-extractors and MSI with embedded CABs, use Import EXE.cmd in Windows.");
    text += "\n\n";
    text += tr("Try Install games or press Win+R and enter Counter.exe. "
               "No .NET, Direct3D, drivers, external DLLs or network in the interpreter.");
    if (wineAvailable()) {
        text += "\n\n";
        text += tr("Use Open in Wine for a separate 32-bit and 64-bit Windows environment. Programs on C: are saved.");
    }
    showAlert(host, {tr("Compatibility"), text, {tr("OK")}});
}

void showInstalled()
{
    if (!Library::current) showLibrary();
    if (Library::current) Library::current->installed();
}

void showLibrary()
{
    auto area = Application::get().workArea();
    auto* w = Window::create({.title = tr("Windows Programs"), .size = {std::min(744.f, area.w - 28),
                              std::min(610.f, area.h - 20)}, .minSize = {584, 400}});
    w->setContent<Library>(w, 0);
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
        {tr("Installed"), showInstalled},
        {tr("Compatibility"), [&app] { showInfo(app.activeWindow()); }},
    }}});
    return app.run();
}
