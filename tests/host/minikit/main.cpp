#include <unistd.h>

#include "kit.h"

static std::string root;

std::string testRoot() { return root; }
void picture(Window* w, const std::string& name)
{
    ui::advance(0);
    CHECK(ui::savePng(w->snapshot(), "tests/out/minikit/" + name + ".png"));
}

int main(int argc, char** argv)
{
    char here[1024];
    if (!getcwd(here, sizeof(here))) return 1;
    root = std::string(here) + "/build/host/minikit/root";
    std::string dist = std::string(here) + "/assets/dist", library = root + "/System/Library";
    for (const char* dir : {"/System", "/Users/test/Documents", "/Users/test/Downloads", "/Users/test/Pictures", "/Temporary"})
        base::makeDirs(root + dir);
    base::makeDirs(std::string(here) + "/tests/out/minikit");
    if (access(library.c_str(), F_OK) && symlink(dist.c_str(), library.c_str())) {
        perror("symlink");
        return 1;
    }
    setenv("MINIOS_ROOT", root.c_str(), 1);
    setenv("HOME", (root + "/Users/test").c_str(), 1);
    return runTests(argc, argv);
}
