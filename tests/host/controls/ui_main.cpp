#include <unistd.h>

#include <random>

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

// Longer words of another language fit as well.
TEST(translated)
{
    base::setLanguage("uk");
    base::loadTranslations("examples/gallery/uk.lang");
    for (int i = 0; i < kPageCount; i++) {
        ui::begin();
        auto* w = Window::create({.title = tr("Controls"), .size = {860, 580}});
        w->setContentView(makeGallery(i));
        w->show();
        ui::advance(700);
        if (i < 5) picture(w, std::string("gallery-") + kPages[i].name + "-uk");
    }
    CHECK(std::string(tr("Buttons")) != "Buttons");
    base::setLanguage("en");
}

// Whatever the user does to the gallery, nothing crashes or runs away.
TEST(monkey)
{
    for (unsigned seed = 1; seed <= 6; seed++) {
        ui::begin({.dark = seed % 2 == 0, .textScale = seed == 3 ? 1.5f : 1, .scale = seed == 4 ? 1.25f : 1});
        std::mt19937 rnd(seed);
        auto pick = [&](int n) { return static_cast<int>(rnd() % static_cast<unsigned>(n)); };
        auto* w = Window::create({.title = "Controls", .size = {760, 480}});
        w->setContentView(makeGallery(0));
        w->show();
        static const char* const keys[] = {"Tab", "Shift+Tab", "Space", "Enter", "Escape", "Up", "Down", "Left", "Right", "Home", "End",
            "PageUp", "PageDown", "Shift+Down", "Ctrl+A", "Ctrl+C", "Ctrl+X", "Ctrl+V", "Ctrl+Z", "Ctrl+Shift+Z", "Backspace",
            "Delete", "Ctrl+Backspace", "Ctrl+Delete", "Shift+End", "Ctrl+Space", "Alt+Up", "Alt+Down", "Ctrl+Right", "Ctrl+Shift+Left"};
        for (int step = 0; step < 500; step++) {
            if (step % 50 == 0) {          // another page, chosen in the sidebar
                ui::key("Escape");
                ui::advance(400);
                ui::click(w, {60, 60.0f + 28 * static_cast<float>((step / 50 + static_cast<int>(seed)) % kPageCount)});
            }
            // Coordinates of the window with the keyboard: a menu, if one is open.
            Window* target = ui::keyWindow() ? ui::keyWindow() : w;
            Point p = target == w ? Point{static_cast<float>(180 + pick(600)), static_cast<float>(40 + pick(460))}
                                  : Point{static_cast<float>(pick(150)), static_cast<float>(pick(150))};
            Mods mods{.shift = pick(5) == 0, .ctrl = pick(6) == 0};
            switch (pick(10)) {
            case 0: case 1: ui::click(target, p, 1, 1 + pick(3), mods); break;
            case 2: ui::click(target, p, 2); break;
            case 3: if (target == w) ui::drag(w, p, {p.x + static_cast<float>(pick(300) - 150), p.y + static_cast<float>(pick(300) - 150)}, mods); break;
            case 4: ui::wheel(target, p, static_cast<float>(pick(41) - 20), static_cast<float>(pick(9) - 4)); break;
            case 5: ui::type(pick(2) ? "a b" : "\xD1\x97\xE2\x82\xAC" "e\xCC\x81"); break;
            case 6: ui::advance(pick(500)); break;
            case 7: ui::dropOn(target, p, DataBundle::text("dropped\ntext")); break;
            default: ui::key(keys[pick(sizeof(keys) / sizeof(keys[0]))]); break;
            }
            if (step % 25 == 0) w->snapshot();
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
