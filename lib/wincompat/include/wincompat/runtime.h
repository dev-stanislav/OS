// Windows application compatibility in MiniOS userspace.
// Each instance owns a virtual CPU and memory. The executable is data only:
// no instruction in the input file runs on the host processor.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wincompat
{
using std::string;
using std::vector;

enum class State { Empty, Running, Sleeping, Input, Dialog, Messages, Exited, Error };
enum class ControlKind { Label, Button, Edit, Check, Group, Progress, Combo };

struct Program {
    string name;
    bool x64 = false;
    bool graphical = false;
    uint32_t imageBytes = 0;
    uint32_t entryRva = 0;
    uint32_t imports = 0;
    vector<string> libraries;
};

struct Dialog {
    string title, message;
    unsigned style = 0;
};

// Names belong to the application's virtual C: drive. The MiniOS front
// end validates them independently before installing a package.
struct File {
    string name, bytes;
    bool directory = false, removed = false, asset = false;
};

struct Control {
    uint32_t id = 0;
    int x = 0, y = 0, w = 0, h = 0;
    ControlKind kind = ControlKind::Label;
    uint32_t style = 0;
    string text;
    bool visible = true, enabled = true, checked = false;
    bool status = false;
    int value = 0, limit = 100;
    vector<string> options;
    vector<uint64_t> itemData;
    int selected = -1;
};

struct Drawing {
    enum Kind { Text, Line, Box, Ellipse, Fill } kind = Text;
    int x = 0, y = 0, x2 = 0, y2 = 0;
    uint32_t color = 0xff000000, fill = 0;
    int thickness = 1;
    int fontSize = 14;
    bool bold = false;
    string text;
};

struct Command {
    string text;
    unsigned id = 0, submenu = 0;
    bool separator = false, enabled = true, checked = false;
};

struct Menu {
    static constexpr unsigned first = 0x3000;
    vector<Command> entries;
    bool exists = false;
};

struct Window {
    string title;
    int width = 480, height = 300;
    bool exists = false, visible = false;
    bool modal = false;
    uint32_t generation = 0;
    int initialFocus = -1;
    uint32_t background = 0xfff4f5f7;
    vector<Control> controls;
    vector<Menu> menus;
    unsigned menu = 0, menuRevision = 0;
    // Top-down opaque ARGB. Allocated on the first bitmap operation.
    vector<uint32_t> pixels;
    vector<Drawing> drawing;
    uint32_t revision = 0;
};

class Runtime
{
public:
    Runtime();
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // First argument is the program's display name. Nothing in the image
    // grants access to MiniOS paths, devices, services or host DLLs.
    bool load(std::string_view file, const vector<string>& args);
    // An optional, private virtual drive. Only the embedding MiniOS program
    // can import or commit this bounded snapshot. No path in it is a host path.
    bool restore(std::string_view data);
    bool mount(const string& path, string bytes, bool directory = false);
    const vector<File>& files() const;
    bool hasPrograms() const;
    bool modified() const;
    string snapshot() const;
    void saved();
    State step(uint64_t monotonicMs, unsigned budget = 20000);
    State state() const;
    // Milliseconds until another step is useful, -1 if waiting for external input.
    int nextDelay() const;
    const Program& program() const;
    const string& error() const;
    const string& output() const;
    uint32_t exitCode() const;
    uint64_t instructions() const;
    const Dialog& dialog() const;
    const Window& window() const;

    void submit(const string& line);
    void endInput();
    void answer(int result);
    void click(unsigned index);
    void choose(unsigned index, int option);
    void command(unsigned menu, unsigned index);
    void edit(unsigned index, const string& text);
    void mouse(int x, int y, bool down, unsigned button = 1);
    void move(int x, int y);
    void activate(bool active);
    void releaseKeys();
    void key(unsigned code, bool down, unsigned character = 0);
    void requestClose();
    void stop();

private:
    struct Process* p;
};
}
