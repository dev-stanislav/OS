// These tests read PE files as data. They never start a native Windows process.
#include "engine.h"
#include <cstdio>
#include <fstream>
#include <iterator>

using namespace wincompat;

static int failed;
static string folder;
static string current;

static bool check(bool ok, const char* what)
{
    if (!ok) {
        fprintf(stderr, "FAIL %s: %s\n", current.c_str(), what);
        ++failed;
    }
    return ok;
}

static string example(const string& name)
{
    current = name;
    std::ifstream stream(folder + "/" + name, std::ios::binary);
    check(stream.good(), "missing EXE");
    return string(std::istreambuf_iterator<char>(stream), {});
}

static bool advance(Runtime& r, State expected, unsigned tick = 1000)
{
    for (int i = 0; i < 40; ++i) {
        if (r.step(tick, 5000) != State::Running) break;
    }
    if (r.state() != expected)
        fprintf(stderr, "%s: state=%d, %s, output=%s\n", current.c_str(), int(r.state()), r.error().c_str(), r.output().c_str());
    return check(r.state() == expected, "unexpected execution state");
}

static bool start(Runtime& r, string name, State expected)
{
    bool ok = r.load(example(name), {name, "Mini OS", "two"});
    if (!check(ok, r.error().c_str())) return false;
    if (!advance(r, expected)) return false;
    printf("OK %-17s %s, %u imports, %llu instructions\n", name.c_str(), r.program().x64 ? "x64" : "x86",
           r.program().imports, (unsigned long long)r.instructions());
    return true;
}

static void examples()
{
    Runtime r;
    if (start(r, "Hello32.exe", State::Exited)) {
        check(!r.program().x64 && !r.program().graphical, "x86 console image");
        check(r.exitCode() == 0, "exit status");
        check(r.output().find("Sum 1..10 = 55") != string::npos, "integer calculation and formatting");
        check(r.output().find("\"Mini OS\" two") != string::npos, "quoted command line");
    }
    if (check(r.load(example("Hello32.exe"), {"Hello32.exe", "--sum"}), "x86 scanf")) {
        advance(r, State::Input);
        r.submit("2147483647");
        advance(r, State::Input);
        r.submit("1");
        advance(r, State::Exited);
        check(r.output().find("Sum = 2147483648") != string::npos, "x86 scanf, 64-bit result");
    }
    if (start(r, "Echo64.exe", State::Input)) {
        check(r.program().x64 && !r.program().graphical, "x64 console image");
        r.submit("Вась");
        advance(r, State::Exited);
        check(r.output().find("Hello, Вась!") != string::npos, "round-trip console input");
        check(r.exitCode() == 0, "successful write");
    }
    if (start(r, "Welcome32.exe", State::Dialog)) {
        check(r.dialog().message.find("Вітаю") == 0 && r.dialog().style == 0x24, "Ukrainian wide message box");
        r.answer(6);
        advance(r, State::Dialog);
        check(r.dialog().title == "Unicode", "dialog callback");
        r.answer(1);
        advance(r, State::Exited);
    }
    if (start(r, "Counter.exe", State::Messages)) {
        const auto& v = r.window().controls;
        check(r.program().graphical && r.window().visible, "visible top-level window");
        if (check(v.size() == 5, "counter controls")) {
            r.click(4);
            r.click(4);
            r.click(2);
            advance(r, State::Messages);
            check(v[1].text == "1", "queued click messages");
            r.click(3);
            advance(r, State::Messages);
            check(v[1].text == "0", "reset button");
        }
        r.requestClose();
        advance(r, State::Exited);
        check(!r.window().visible && !r.exitCode(), "WM_CLOSE, WM_DESTROY and WM_QUIT");
    }
    if (start(r, "Convert.exe", State::Messages)) {
        const auto& v = r.window().controls;
        if (check(v.size() == 5, "converter controls")) {
            r.edit(1, "-40");
            r.click(2);
            advance(r, State::Messages);
            check(v[4].text == "-40.0 F", "negative conversion");
            r.edit(1, "212");
            r.click(3);
            advance(r, State::Messages);
            check(v[4].text == "100.0 C", "conversion and division");
            r.edit(1, "bad");
            r.click(2);
            advance(r, State::Messages);
            check(v[4].text == "Enter a whole number", "invalid input");
        }
    }
    if (start(r, "Stopwatch32.exe", State::Messages)) {
        check(r.window().drawing.size() == 7, "GDI paint");
        r.click(0);
        advance(r, State::Messages, 1200);
        advance(r, State::Messages, 3570);
        if (check(!r.window().drawing.empty(), "timer paint"))
            check(r.window().drawing.back().text == "00:02.3", "elapsed time with tenths");
        r.click(0);
        advance(r, State::Messages, 3600);
        auto steps = r.instructions();
        advance(r, State::Messages, 9900);
        check(r.instructions() == steps, "idle after KillTimer");
        r.requestClose();
        advance(r, State::Exited, 10000);
    }
}

static void storage()
{
    Runtime r;
    if (start(r, "Notes.exe", State::Messages) && check(r.window().controls.size() == 3, "note controls")) {
        const string sample = "Привіт, MiniOS!\nSecond line 🚀";
        r.edit(2, sample);
        r.click(1);
        advance(r, State::Messages);
        check(r.modified(), "WriteFile changed data");
        string saved = r.snapshot();
        r.saved();
        check(!r.modified(), "commit completed");
        r.edit(2, "Do not save");
        r.requestClose();
        advance(r, State::Dialog);
        r.answer(2);
        advance(r, State::Messages);
        check(r.window().visible, "cancel close");
        r.requestClose();
        advance(r, State::Dialog);
        r.answer(7);
        advance(r, State::Exited);
        check(r.load(example("Notes.exe"), {"Notes.exe"}) && r.restore(saved), "restore note");
        advance(r, State::Messages);
        if (check(r.window().controls.size() == 3, "reopened editor"))
            check(r.window().controls[2].text == sample, "Unicode file round trip");
        check(!r.modified(), "no write on open");
        check(r.load(example("Notes.exe"), {}) && !r.restore(saved.substr(0, saved.size() - 1)), "reject partial file");
    }
    if (start(r, "Tasks32.exe", State::Messages) && check(r.window().controls.size() == 10, "task list controls")) {
        r.edit(3, "Перший пункт");
        r.edit(5, "Second");
        r.click(2);
        advance(r, State::Messages);
        check(r.window().controls[0].text == "1 of 4 complete", "checkbox status");
        r.requestClose();
        advance(r, State::Exited);
        check(r.modified(), "fwrite saves tasks");
        string saved = r.snapshot();
        check(r.load(example("Tasks32.exe"), {"Tasks32.exe"}) && r.restore(saved), "restore task list");
        advance(r, State::Messages);
        const auto& controls = r.window().controls;
        if (check(controls.size() == 10, "reopened tasks"))
            check(controls[2].checked && controls[3].text == "Перший пункт" && controls[5].text == "Second",
                  "checkbox and edit fields persisted");
    }
    if (check(r.load(example("Notes.exe"), {}), "installed app setup")) {
        check(r.mount("DATA", {}, true) && r.mount("DATA/map.txt", "floor"), "mount game resources");
        check(!r.modified() && r.snapshot().size() == 7, "game assets are not copied into saves");
        check(r.mount("notes.txt", string("A\0B\0", 4)), "installed default");
        advance(r, State::Messages);
        check(r.window().controls[2].text == "AB", "default text loaded");
        r.edit(2, "OK");
        r.click(1);
        advance(r, State::Messages);
        string overlay = r.snapshot();
        check(overlay.find("floor") == string::npos, "save contains only modified files");
        check(r.load(example("Notes.exe"), {}) && r.restore(overlay) &&
              r.mount("NOTES.TXT", string("X\0", 2)), "overlay after reinstall");
        advance(r, State::Messages);
        check(r.window().controls[2].text == "OK", "save overrides installed data");
        overlay[4] = '1';
        check(r.load(example("Notes.exe"), {}) && r.restore(overlay), "read previous MWFS1 files");
    }
    Process drive;
    check(drive.makeDirectory("Arcade"), "create directory");
    check(drive.makeDirectory("Arcade\\Maps"), "create nested directory");
    check(!drive.removeDirectory("Arcade"), "keep nonempty folder");
    check(!drive.openFile("Arcade\\Missing\\x", 3, 2), "require parent");
    drive.currentDirectory = "Arcade\\Maps";
    Word maps = drive.openFile("level.dat", 3, 2);
    check(maps && drive.findFile("Arcade\\maps\\LEVEL.DAT") >= 0, "working folder");
    check(!drive.openFile("..\\..\\..\\out.dat", 3, 2), "no escape from drive");
    if (auto* item = drive.handle(maps)) *item = {};
    check(drive.removeFile("Level.Dat"), "delete from working directory");
    drive.currentDirectory.clear();
    check(drive.removeDirectory("Arcade\\Maps") && drive.removeDirectory("Arcade"), "remove empty folders");
    check(!drive.openFile("C:\\Windows\\file.txt", 3, 2), "outside virtual directory");
    check(!drive.openFile("../file.txt", 3, 2), "parent names");
    Word id = drive.openFile("C:\\Programs\\File.txt", 3, 2);
    if (auto* h = drive.handle(id)) {
        check(drive.writeFile(*h, "42"), "binary write");
        check(!drive.truncateFile(h->file, MaxStorage + 1), "bound private drive");
        check(drive.files[h->file].bytes == "42", "failed growth keeps previous data");
        check(!drive.removeFile("file.txt"), "file still in use");
        *h = {};
        check(drive.removeFile("FILE.TXT"), "case insensitive deletion");
    } else check(false, "open private file");
}

static void display()
{
    Runtime r;
    auto exe = example("Display.exe");
    auto success = [&] {
        if (r.exitCode()) fprintf(stderr, "Display.exe failed at display.c line %u\n", r.exitCode());
        check(r.exitCode() == 0, "DirectDraw exit");
    };
    if (check(r.load(exe, {"Display.exe", "8"}), "load indexed display")) {
        if (advance(r, State::Dialog)) {
            const auto& frame = r.window().pixels;
            if (check(frame.size() == 320 * 200, "DirectDraw fullscreen")) {
                check(frame[33 * 320 + 42] == 0xfff66000, "palette animation after Flip");
                check(frame[33 * 320 + 41] == 0xff0000fa, "transparent index preserved the background");
            }
            r.answer(1);
            advance(r, State::Exited);
        }
        success();
    }
    if (check(r.load(exe, {"Display.exe"}), "load windowed display")) {
        advance(r, State::Exited);
        success();
        const auto& frame = r.window().pixels;
        if (check(frame.size() == 320 * 240, "DirectDraw 7 window")) {
            check(frame[24 * 320 + 32] == 0xffff0000, "locked surface rectangle");
            check(frame[51 * 320 + 41] == 0xff0000ff, "GDI on DirectDraw surface");
            check(frame[239 * 320 + 319] == 0xff00ff00, "clipped 16-to-32 bit stretch");
        }
    }
}

static void standard()
{
    Runtime r;
    display();
    auto console = example("standard.exe");
    if (check(r.load(console, {"standard.exe", "board"}), "CRT game board")) {
        advance(r, State::Exited);
        if (r.exitCode()) fprintf(stderr, "Board check failed with code %u\n", r.exitCode());
        check(r.exitCode() == 0, "CRT qsort callbacks, scanning, character classes and geometry");
    }
    if (check(r.load(console, {"standard.exe", "15", "27"}), "CRT console")) {
        advance(r, State::Exited);
        check(r.output() == "Sum of 2 values: 42\natexit\n", "CRT startup, arguments and shutdown");
        check(r.exitCode() == 0, "CRT exit code");
    }
    if (check(r.load(console, {"standard.exe", "read"}), "CRT formatted input")) {
        advance(r, State::Input);
        r.submit("6");
        advance(r, State::Input);
        r.submit("7 result");
        advance(r, State::Exited);
        check(!r.exitCode() && r.output().find("result=42") != string::npos, "scanf across lines and snprintf");
    }
    if (start(r, "standard-gui.exe", State::Dialog)) {
        check(r.dialog().message == "Hello from WinMain!", "WinMain");
        r.answer(1);
        advance(r, State::Exited);
        check(r.exitCode() == 0, "WinMain exit");
    }
    if (start(r, "Packing.exe", State::Messages)) {
        auto& window = r.window();
        auto& controls = window.controls;
        check(window.title == "Box planner", "LoadStringW and dialog title");
        if (!check(controls.size() == 9, "DIALOGEX children")) return;
        check(controls[3].selected == 1 && controls[3].options.size() == 3, "RCDATA and CB_ADDSTRING");
        check(controls[5].text == "3 boxes, 6 free slots", "initial calculation");
        r.choose(3, 2);
        advance(r, State::Messages);
        check(controls[5].text == "2 boxes, 6 free slots", "CBN_SELCHANGE");
        r.edit(2, "0");
        r.click(8);
        advance(r, State::Messages);
        check(controls[5].text == "Enter a quantity from 1 to 99999.", "string table");
        r.edit(2, "42");
        r.click(8);
        advance(r, State::Messages);
        check(controls[5].text == "4 boxes, 6 free slots", "WM_COMMAND from default button");
        r.click(6);
        advance(r, State::Messages);
        check(window.title == "About the planner" && controls.size() == 2, "named standard DIALOG");
        r.click(1);
        advance(r, State::Exited);
        check(r.exitCode() == 0, "EndDialog result");
    }
    if (check(r.load(example("Packing.exe"), {"Packing.exe"}), "load modal dialog")) {
        advance(r, State::Messages);
        r.requestClose();
        advance(r, State::Exited);
        check(!r.exitCode(), "closing a dialog sends IDCANCEL");
    }
}

static void validation()
{
    Runtime r;
    string source = example("Hello32.exe");
    if (source.size() < 512) return;
    auto u32 = [&](unsigned offset) {
        uint32_t x = 0;
        memcpy(&x, source.data() + offset, 4);
        return x;
    };
    unsigned pe = u32(60), opt = pe + 24;
    auto bad = [&](size_t offset, uint32_t x, const char* reason) {
        string file = source;
        memcpy(file.data() + offset, &x, 4);
        check(!r.load(file, {}) && r.state() == State::Error && r.error().find(reason) != string::npos, reason);
    };
    bad(0, 0, "MZ");
    bad(60, 0xfffffffc, "PE");
    bad(pe + 4, 0xaa64, "CPU");
    bad(opt + 16, 0, "entry point");
    bad(opt + 56, 0x70000000, "48 MiB");
    bad(opt + 96 + 14 * 8, 32, ".NET");
    bad(opt + 104, 0xfffffffc, "import directory");
    for (size_t n : {0u, 31u, 63u, 74u, 192u, 256u, 511u})
        check(!r.load(string_view(source).substr(0, n), {}), "truncated image");
    check(r.load(source, {"ok.exe"}), "can load again after errors");
    r.step(500, 1);
    check(r.instructions() == 1, "scheduler budget");
    r.stop();
    check(r.state() == State::Exited && r.exitCode() == 130, "cancel");
    check(decodeWide(encodeWide("Україна 🚀")) == "Україна 🚀", "UTF-16 surrogate pairs");
    Process p;
    if (check(p.load(source, {}), "image permissions")) {
        p.write(p.cpu.ip, 1, 0);
        check(p.state == State::Error, "read-only code");
    }
    Process q;
    if (check(q.load(source, {}), "data permissions")) {
        q.cpu.ip = q.argsA;
        q.instruction();
        check(q.state == State::Error, "no instructions in virtual data areas");
    }
}

int graphics(const string& image);
int games(const string& installer);

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    folder = argv[1];
    examples();
    validation();
    storage();
    failed += graphics(example("Hello32.exe"));
    failed += graphics(example("Echo64.exe"));
    failed += games(example("ArcadeSetup.exe"));
    for (int i = 2; i < argc; ++i) {
        if (string(argv[i]) == "--crt-examples" && i + 1 < argc) folder = argv[++i];
        else if (string(argv[i]) == "--mingw") folder = argv[1];
        else return 2;
        printf("Testing native Windows C programs in %s\n", folder.c_str());
        standard();
    }
    printf("Wincompat checks: %d failures\n", failed);
    return failed ? 1 : 0;
}
