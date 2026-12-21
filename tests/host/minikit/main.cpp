#include <unistd.h>

#include "../../../assets/tokens/luma_tokens.hpp"
#include "core/tokens.h"
#include "kit.h"

static std::string root;

std::string testRoot() { return root; }
void picture(Window* w, const std::string& name)
{
    ui::advance(0);
    CHECK(ui::savePng(w->snapshot(), "tests/out/minikit/" + name + ".png"));
}

// lib/minikit/src/core/tokens.h is a copy of the design system's tokens.
TEST(tokens_agree)
{
    namespace t = mk::tokens;
    constexpr size_t roles = sizeof(luma::Palette) / sizeof(uint32_t);
    EQUAL(sizeof(t::roles) / sizeof(t::roles[0]), roles);
    uint32_t light[roles], dark[roles];
    memcpy(light, &luma::kLight, sizeof(light));
    memcpy(dark, &luma::kDark, sizeof(dark));
    for (size_t i = 0; i < roles; i++) CHECK(t::roles[i].light == light[i] && t::roles[i].dark == dark[i]);
    EQUAL(sizeof(t::accents) / sizeof(t::accents[0]), sizeof(luma::kAccents) / sizeof(luma::kAccents[0]));
    for (size_t i = 0; i < sizeof(t::accents) / sizeof(t::accents[0]); i++) {
        EQUAL(std::string(t::accents[i].name), std::string(luma::kAccents[i][0].name));
        for (int d = 0; d < 2; d++) {
            const luma::Accent& a = luma::kAccents[i][d];
            const t::AccentTone& b = d ? t::accents[i].dark : t::accents[i].light;
            CHECK(a.fill == b.fill && a.hover == b.hover && a.pressed == b.pressed && a.text == b.text);
        }
    }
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
