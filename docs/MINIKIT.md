# MiniKit

MiniKit is the C++ framework of MiniOS for programs with windows. An
application links `libminikit`, includes one header and gets views, layout,
standard controls, menus, dialogs, files, the clipboard and drag and drop, all
drawn in the look described in [DESIGN.md](DESIGN.md).

```cpp
#include <minikit/minikit.h>
```

The headers in `lib/minikit/include/minikit/` are the reference; this guide
explains how the parts work together. `examples/hello` is a complete small
application, `examples/gallery` shows every control. The code blocks below are
compiled and run by the host suite `minikit` (`tests/host/minikit/guide_test.cpp`).

## A first application

```cpp
int helloMain(int argc, char** argv)
{
    mk::Application app("hello", argc, argv);
    app.onLaunch = [] {
        auto* window = mk::Window::create({.title = "Hello", .size = {320, 160}});
        auto* column = window->setContent<mk::VStack>(12, mk::Insets(20));
        auto* label = column->add<mk::Label>("Hello, MiniOS!");
        column->add<mk::Button>("Greet", [label] { label->setText("Nice to meet you."); });
        window->show();
    };
    return app.run();
}
```

* `Application` connects to the window server (it ends the program with a message
  when there is none) and reads the bundle's `app.json`. The id is the name of
  the bundle: `/Applications/hello.miniapp`.
* `run()` calls `onOpen(files)` when the program was started with files and
  `onLaunch()` otherwise, then handles events until the last window is closed,
  or `quit()`. With `quitWithLastWindow = false` it goes on without windows.
* Windows are created with `new` (or `Window::create`) and destroy themselves
  when they are closed. Do not delete them and do not keep pointers beyond
  `onClosed`.

An application is a directory with `app.json`, sources and optional resources:
`apps/<id>/` in the source tree becomes `/Applications/<id>.miniapp`. The fields
of `app.json` are described in `<base/apps.h>`. Icons are named by path:
`symbols/search` (one colour, tinted), `apps/editor`, `files/text`, or the path
of an SVG or picture file.

## Views

Everything in a window is a `View`. A view owns its children; `add<T>(...)`
creates one inside its parent and returns a plain pointer, valid while the child
is in the tree. Everything runs on the main thread.

```cpp
class Dial : public mk::View {
public:
    float value = 0.3f;
    std::function<void(float)> onChange;

    Dial() { focusable = true; }
    mk::Size measure(mk::Size) override { return {160, 28}; }
    void paint(mk::Painter& p) override
    {
        const mk::Theme& t = mk::theme();
        mk::Rect r = bounds().inset(2);
        p.fill(r, t.radius, t.control);
        p.fill({r.x, r.y, r.w * value, r.h}, t.radius, t.accent);
        p.stroke(r, t.radius, 1, hovered() ? t.separatorStrong : t.separator);
        if (focusRingVisible()) p.focusRing(r, t.radius);
    }
    bool mouseDown(const mk::MouseEvent& e) override { mouseDrag(e); return true; }
    void mouseDrag(const mk::MouseEvent& e) override { set(e.pos.x / bounds().w); }
    void mouseEnter() override { invalidate(); }
    void mouseLeave() override { invalidate(); }
    bool keyDown(const mk::KeyEvent& e) override
    {
        if (e.code == KEY_LEFT) set(value - 0.1f);
        else if (e.code == KEY_RIGHT) set(value + 0.1f);
        else return false;              // somebody else may want the key
        return true;
    }
private:
    void set(float v)
    {
        value = std::clamp(v, 0.0f, 1.0f);
        invalidate();
        if (onChange) onChange(value);
    }
};
```

Rules that keep views correct and fast:

* `paint()` only draws. State changes call `invalidate()` (look changed) or
  `relayout()` (size may have changed); drawing follows once per frame, limited
  to the changed areas.
* Return `true` from an event function when the event was used. Otherwise the
  parent is asked. The view that accepts `mouseDown` gets all moves and the
  release, also outside of its bounds.
* Colours, fonts and metrics always come from `theme()`, at the time of painting.
  Then light, dark, high contrast, accent colours and text scale just work.
* A view removed inside its own callback lives until the event is over.

## Units and pixels

All coordinates are logical units. With a display scale of 1.5, one unit is one
and a half pixels; frames are rounded to whole pixels, `hline()`, `vline()` and
`stroke()` draw crisp lines, icons and text are drawn at the real resolution.
Nothing in an application needs to know the scale, except code that prepares
images (`Window::scale()`).

## Layout

`HStack` and `VStack` place children in a row or column. `layout.grow` divides
the free space, `layout.shrink` lets a view give way when space is short.
`Grid`, `Flow`, `ZStack`, `Pages`, `SplitView`, `ScrollView` and `Card` cover
the rest.

```cpp
std::unique_ptr<mk::View> searchBar(std::function<void(const std::string&)> search)
{
    auto row = std::make_unique<mk::HStack>(8, mk::Insets(12));
    auto* field = row->add<mk::TextField>("", "Search");
    field->icon = "symbols/search";
    field->layout.grow = 1;                     // takes what the button leaves
    field->onSubmit = search;
    auto* go = row->add<mk::Button>("Go", [field, search] { search(field->text()); });
    go->layout.minWidth = 64;
    return row;
}
```

A container of your own overrides two functions: `measure(available)` returns the
natural size, asking children with `child->measured(...)`; `arrange()` calls
`child->setFrame(...)` for each child. Results of `measured()` are cached until
`relayout()`, so asking twice costs nothing.

## Menus and shortcuts

The application menu (About, Settings, Hide, Quit), Window and Help are made by
MiniKit. The application adds what is between them:

```cpp
void installMenus(mk::Application& app, std::function<void()> save, bool* wrap)
{
    app.onSettings = [] { /* show the settings window */ };
    app.setMenus({
        mk::MenuItem("File", {
            mk::MenuItem("Save", save, "Ctrl+S", "symbols/save"),
        }),
        mk::MenuItem("Edit", mk::standardEditItems()),
        mk::MenuItem("View", {
            mk::MenuItem("Wrap lines", [wrap] { *wrap = !*wrap; }).checkIf([wrap] { return *wrap; }),
        }),
    });
}
```

`enableIf` and `checkIf` are asked when a menu opens and before a shortcut runs.
Call `updateMenus()` when titles or the structure change. Shortcuts are written
as `Ctrl+Shift+S`, `F5`, `Alt+Left`; they mean the key at that place of a US
keyboard, so `Ctrl+S` works in every keyboard layout.

A context menu is a function that builds it when it is needed. `Menu::popup()`
opens one at any point, `Menu::popupBelow()` under a button.

```cpp
void addContextMenu(mk::View* view, std::function<void()> remove)
{
    view->contextMenu = [remove] {
        return mk::Menu({mk::MenuItem("Remove", remove, "Delete", "symbols/trash")});
    };
}
```

A key goes to the focused view and its parents, then to window shortcuts
(`Window::addShortcut`), the menus and `Window::onKey`. What is left moves the
focus (Tab, arrow keys), presses the default button (Enter) or the cancel button
(Escape).

## Dialogs

Dialogs do not block. The callback gets the answer; it is not called when the
parent window disappears first.

```cpp
void confirmDelete(mk::Window* window, const std::string& name, std::function<void()> remove)
{
    mk::AlertOptions o;
    o.title = "Delete \"" + name + "\"?";
    o.message = "This cannot be undone.";
    o.kind = mk::AlertOptions::Warning;
    o.buttons = {"Cancel", "Delete"};           // the last one is the main action
    o.cancel = 0;
    o.destructive = true;                       // red, and Enter does not press it
    mk::showAlert(window, o, [remove](int button, bool) { if (button == 1) remove(); });
}
```

`showError`, `askText`, `showFileDialog`, `showColorPicker` and `authorize` work
in the same way. `Popover::show()` puts any view into a panel at another view.

To ask before closing, return `false` from `Window::onClose`, show the question,
and call `window->destroy()` when the user agrees. When this happened while the
application was quitting, quitting continues.

## Time and other threads

```cpp
void countLines(const std::string& path, mk::Label* result)
{
    auto lines = std::make_shared<long>(0);
    mk::runAsync([=] {                          // on a worker thread
        std::string text;
        if (base::readFile(path, &text)) *lines = std::count(text.begin(), text.end(), '\n');
    }, [=] {                                    // back on the main thread
        result->setText(std::to_string(*lines) + " lines");
    });
}
```

Views may only be used on the main thread. Other threads hand over work with
`post()`. Here the caller promises that the label still exists when the work is
done; a view that can disappear meanwhile must be protected, for example with a
`std::weak_ptr` captured by the second function.

`startTimer()` and `FileWatch` complete the set. `animate()` runs a function once
per frame; it stops when its view is destroyed and jumps to the end when the user
prefers reduced motion:

```cpp
void fadeIn(mk::View* view)
{
    view->setOpacity(0);
    mk::animate(view, 200, mk::Easing::EaseOut,
                [view](float t) { view->setOpacity(t); });
}
```

An idle application must not use the processor: no polling timers. Watch the
file, or let the other side call.

## Clipboard, drag and drop

Both carry a `DataBundle`: the same contents in several formats.

```cpp
class DropZone : public mk::View {
public:
    std::vector<std::string> files;
    mk::Size measure(mk::Size) override { return {200, 80}; }
    int dragOver(const mk::DragEvent& e) override
    {
        return e.data->has("text/uri-list") ? mk::DropCopy : mk::DropNone;
    }
    int dropped(const mk::DragEvent& e) override
    {
        files = e.data->filePaths();
        return files.empty() ? mk::DropNone : mk::DropCopy;
    }
};
```

While a drag is above a view, only the names of the formats are known; the
contents come with the drop. Dragging out starts with `View::startDrag()` in
`mouseDrag()`. `clipboard::getText()` answers later, because the contents may
come from another program. Treat both as untrusted input.

## Testing

`lib/minikit/src/testing.h` runs windows without a window server, with a clock
that only moves when the test says so. Native suites add `-Ilib/minikit/src`;
`tests/host/minikit/suite.mk` shows which sources to compile.

```cpp
void testSearch()
{
    std::string asked;
    mk::testing::begin();
    auto* w = mk::Window::create({.title = "T", .size = {300, 200}});
    w->setContentView(searchBar([&](const std::string& s) { asked = s; }));
    w->show();
    mk::testing::key("Tab");
    mk::testing::type("moon");
    mk::testing::key("Enter");
    CHECK(asked == "moon");
}
```

`begin({.dark = true, .scale = 1.5f})` selects the look, `Window::snapshot()` and
`testing::savePng()` make a picture of it. Look at the pictures of everything
visible in light and dark and at 125 %.

The same program can run natively against the real window server, without QEMU:
`make -f tests/host/minikit/native.mk` builds the examples into
`build/host/native`, `tests/harness/luma.py` starts the server and drives mouse
and keyboard, `tests/host/minikit/server_test.py` shows how.

## How it works inside

* `src/core`: values, theme, painter, views, containers, event loop, animations.
  `WindowPrivate` (host.h) does layout, painting, focus and input for a tree and
  does not know the window server.
* `src/window`: the connection, windows with their buffers, title bars, menus,
  dialogs, clipboard, `Application`; `shell.cpp` for trusted components.
* A window has up to three buffers in shared memory. Each remembers which areas
  changed since it was drawn; before drawing, those are copied from the buffer on
  screen, so only new damage is painted. After a commit the next frame waits for
  `LUMA_FRAME`.
* Without an `Application` (or connection) windows keep their state locally. That
  is what tests use; the code for layout, painting and input is the same.
