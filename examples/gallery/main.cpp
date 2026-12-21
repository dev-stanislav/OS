// "Controls": shows every control of MiniKit; a place to try them and an
// example of how they are used.
#include "pages.h"

int main(int argc, char** argv)
{
    mk::Application app("gallery", argc, argv);
    app.onLaunch = [] {
        auto* window = mk::Window::create({.title = tr("Controls"), .size = {860, 580}, .minSize = {520, 360},
                                           .autosave = "gallery"});
        window->setSidebarWidth(0);
        window->setContentView(makeGallery());
        window->show();
    };
    app.setMenus({mk::MenuItem(tr("Edit"), mk::standardEditItems())});
    return app.run();
}
