// The example application of MiniKit: a guest book with a document, menus,
// dialogs and files.  docs/MINIKIT.md explains the parts.
#include "guestbook.h"

using namespace mk;

int main(int argc, char** argv)
{
    Application app("hello", argc, argv);

    // Calls a function of the active window; grey while there is none.
    auto item = [](const char* title, Shortcut keys, const char* icon, auto action) {
        return MenuItem(tr(title), [action] { if (auto* w = GuestBookWindow::active()) action(w); }, keys, icon)
            .enableIf([] { return GuestBookWindow::active() != nullptr; });
    };
    app.setMenus({
        MenuItem(tr("File"), {
            MenuItem(tr("New"), [] { GuestBookWindow::open(); }, "Ctrl+N", "symbols/file-new"),
            item("Open...", "Ctrl+O", "symbols/folder-open", [](auto* w) { w->openFile(); }),
            MenuItem::line(),
            item("Save", "Ctrl+S", "symbols/save", [](auto* w) { w->save(); }),
            item("Save as...", "Ctrl+Shift+S", "", [](auto* w) { w->saveAs(); }),
        }),
        MenuItem(tr("Edit"), standardEditItems()),
    });
    app.onLaunch = [] { GuestBookWindow::open(); };
    app.onActivate = [&app] { if (app.windows().empty()) GuestBookWindow::open(); };
    app.onOpen = [](const std::vector<std::string>& files) {
        for (const std::string& f : files) GuestBookWindow::open(f);
    };
    return app.run();
}
