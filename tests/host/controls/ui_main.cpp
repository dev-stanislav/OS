#include <unistd.h>

#include "pages.h"
#include "ui.h"


static std::string root;                // $MINIOS_ROOT: a system made of the source tree

std::string picturePath(const std::string& name) { return "tests/out/controls/" + name + ".png"; }
void picture(Window* w, const std::string& name)
{
    CHECK(ui::savePng(w->snapshot(), picturePath(name)));
}

// Every page of the gallery in both themes.
TEST(pictures)
{
    for (bool dark : {false, true}) {
        for (int i = 0; i < kPageCount; i++) {
            ui::begin({.dark = dark});
            auto* w = Window::create({.title = "Controls", .size = {860, 580}});
            w->setContentView(makeGallery(i));
            w->show();
            ui::advance(700);
            picture(w, std::string("gallery-") + kPages[i].name + (dark ? "-dark" : "-light"));
        }
    }
}

int main(int argc, char** argv)
{
    char here[1024];
    if (!getcwd(here, sizeof(here))) return 1;
    root = std::string(here) + "/build/host/controls/root";
    std::string dist = std::string(here) + "/assets/dist";
    base::makeDirs(root + "/System");
    base::makeDirs(root + "/Users/test");
    base::makeDirs(std::string(here) + "/tests/out/controls");
    if (access((root + "/System/Library").c_str(), F_OK) && symlink(dist.c_str(), (root + "/System/Library").c_str())) {
        perror("symlink");
        return 1;
    }
    setenv("MINIOS_ROOT", root.c_str(), 1);
    setenv("HOME", (root + "/Users/test").c_str(), 1);
    return runTests(argc, argv);
}
