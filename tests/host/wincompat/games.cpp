#include "engine.h"
#include <cstdio>

using namespace wincompat;

namespace
{
bool label(const Runtime& r, const string& text)
{
    for (auto& d : r.window().drawing)
        if (d.kind == Drawing::Text && d.text == text) return true;
    return false;
}

bool click(Runtime& r, unsigned id)
{
    for (unsigned i = 0; i < r.window().controls.size(); ++i)
        if (r.window().controls[i].id == id) { r.click(i); return true; }
    return false;
}

string asset(const Runtime& r, const string& name)
{
    for (const auto& f : r.files()) if (fileEqual(f.name, name)) return f.bytes;
    return {};
}

bool launch(Runtime& game, const Runtime& setup, const string& exe, const string& save = {})
{
    const string prefix = "Mini Arcade\\";
    if (!game.load(asset(setup, prefix + exe), {exe})) return false;
    if (!save.empty() && !game.restore(save)) return false;
    for (const auto& f : setup.files()) {
        if (f.name.find(prefix) != 0 || f.name.find(".exe") != string::npos) continue;
        if (!game.mount(f.name.substr(prefix.size()), f.bytes, f.directory)) return false;
    }
    return true;
}

bool advance(Runtime& game, uint64_t ms, State expected = State::Messages)
{
    for (unsigned i = 0; i < 200; ++i) {
        if (game.step(ms, 20000) != State::Running) break;
    }
    if (game.state() == expected) return true;
    fprintf(stderr, "%s at %llu ms: state %u %s %s\n", game.program().name.c_str(), (unsigned long long)ms,
            unsigned(game.state()), game.error().c_str(), game.dialog().message.c_str());
    return false;
}

bool key(Runtime& game, unsigned code)
{
    game.key(code, true);
    game.key(code, false);
    return advance(game, 1000);
}
}

int games(const string& installer)
{
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) { fprintf(stderr, "FAIL Arcade: %s\n", what); ++failures; }
        return ok;
    };
    Runtime setup, game;
    auto start = [&] {
        return setup.load(installer, {"ArcadeSetup.exe"}) && advance(setup, 1000) &&
               setup.window().title == "Arcade Setup" && !setup.hasPrograms();
    };
    if (!check(start(), "installer starts")) return failures;
    check(click(setup, 2) && advance(setup, 1000, State::Exited) && setup.files().empty(), "cancel without writing");
    if (!check(start(), "restart installer")) return failures;
    check(click(setup, 101) && click(setup, 102) && click(setup, 1) && advance(setup, 1000, State::Dialog),
          "require a game");
    setup.answer(1);
    check(advance(setup, 1000) && click(setup, 102) && click(setup, 1) && advance(setup, 1000, State::Exited) &&
          asset(setup, "Mini Arcade\\DuskRun.exe").empty() && !asset(setup, "Mini Arcade\\TideYard.exe").empty(),
          "selective installation");
    if (!check(start() && click(setup, 1) && advance(setup, 1000, State::Exited) && !setup.exitCode() && setup.hasPrograms(),
               "install from native 32-bit resources")) return failures;
    check(asset(setup, "mini arcade\\maps\\docks.dat").size() == 8 * 96, "nested game data written");
    printf("Arcade Setup: %zu files and folders\n", setup.files().size());
    if (!check(launch(game, setup, "DuskRun.exe") && advance(game, 1000), "Dusk Run launches")) return failures;
    auto& win = game.window();
    if (!check(!game.program().x64 && win.title == "Dusk Run" && win.pixels.size() == 640 * 400 &&
               label(game, "Press Space or click to fly"), "Dusk Run title screen")) return failures;
    auto pixels = win.pixels;
    if (!check(key(game, 32), "press Space")) return failures;
    game.key(38, true);
    check(advance(game, 1032) && advance(game, 1064) && pixels != win.pixels, "held Up and multimedia clock");
    game.activate(false);
    check(advance(game, 1100) && label(game, "Press Space to resume"), "pause when focus is lost");
    pixels = win.pixels;
    game.activate(true);
    check(advance(game, 2000) && pixels == win.pixels, "no movement while paused");
    game.mouse(225, 198, true);
    game.move(225, 198);
    check(advance(game, 2032) && advance(game, 2100), "mouse steering");
    game.mouse(225, 198, false);
    for (unsigned t = 2150; t <= 3600; t += 50)
        if (!check(advance(game, t), "flying frames")) return failures;
    check(!asset(game, "Flight.sav").empty() && label(game, "BEST  5"), "collect crystal and save personal record");
    string flight = game.snapshot();
    check(flight.size() < 128, "save excludes installed art");
    game.requestClose();
    check(advance(game, 3600, State::Exited), "stop Dusk Run");
    check(launch(game, setup, "DuskRun.exe", flight) && advance(game, 1000) && label(game, "BEST  5"), "restore best score");

    if (!check(launch(game, setup, "TideYard.exe") && advance(game, 1000), "Tide Yard launches")) return failures;
    if (!check(game.program().x64 && game.window().title == "Tide Yard" && game.window().pixels.size() == 640 * 400 &&
               label(game, "Open pads   1"), "Tide Yard level one")) return failures;
    pixels = game.window().pixels;
    if (!check(key(game, 39) && pixels != game.window().pixels && label(game, "MOVES  1"), "move right")) return failures;
    game.mouse(100, 200, true, 2);
    game.mouse(100, 200, false, 2);
    check(advance(game, 1000) && pixels == game.window().pixels && label(game, "MOVES  0"), "right click undo");
    check(key(game, 39) && key(game, 39) && label(game, "MOVES  2"), "push a crate");
    string save = game.snapshot();
    check(save.size() < 256 && launch(game, setup, "TideYard.exe", save) && advance(game, 1000) &&
          label(game, "MOVES  2"), "resume a partially completed puzzle");
    if (!check(key(game, 'R'), "restart puzzle")) return failures;
    // Replay legal solutions through the Win32 message loop, including all file reads, saves and presentations.
    const char* paths[] = {
        "RRR", "DURULURR", "RRDRUDLDRUUU", "LDDRULUURRRRLLLLDRRRRRDRRUULDLLUR",
        "UULLLDDRRURRDDLDUUDRRRULRUULLDDDLDRURDLDLLURUUU", "LUULURURRDRLULLDRRDRRRUULDDLLURDRRUULDLDRURDDULLDR",
        "LUUURRDULLDRRLLDDRRRLLLUURRRRRURDDDDUUULLLLLLDDRRRRRLLLLLUURRRRRRDDUULLLLDULLDDRRRRR",
        "DRRUULLDLURUURURRDDDLDRUULULUR"
    };
    for (unsigned i = 0; i < 8; ++i) {
        if (i && !check(key(game, 13), "next dock")) return failures;
        for (const char* s = paths[i]; *s; ++s) {
            auto code = *s == 'U' ? 38 : *s == 'D' ? 40 : *s == 'L' ? 37 : 39;
            if (!check(key(game, code), "dock movement")) return failures;
        }
        if (!check(label(game, "Dock clear!"), "all cargo delivered")) {
            fprintf(stderr, "Dock %u\n", i + 1);
            return failures;
        }
    }
    check(label(game, "All docks clear!"), "finish all eight docks");
    game.requestClose();
    check(advance(game, 1000, State::Exited), "close Tide Yard");
    printf("Dusk Run (x86) and Tide Yard (x64): %d failures\n", failures);
    return failures;
}
