#pragma once
#include "document.h"
#include <minikit/minikit.h>
#include <sys/stat.h>

namespace paint
{
using namespace mk;
using std::string;
using std::vector;

enum Tool { Pen, Erase, Bucket, Picker, Text, Line, Box, Oval, Select, Count };

class Studio final : public View
{
    Window* host;
    Document doc;
    string path;
    struct stat stamp{};
    bool discard = false, question = false, saving = false, closeAfter = false;
    std::shared_ptr<int> life = std::make_shared<int>(0);
    Button *undoButton, *redoButton, *cropButton;

    Tool tool = Pen;
    Color color = 0xff1677ed;
    int size = 7, hover = -1;
    float zoom = 0;
    Point pan{}, anchor{}, start{}, last{}, pointer{-1, -1};
    bool drawing = false, panning = false;
    gfx_rect selection{};
    Image floating;
    gfx_rect origin{};
    bool moving = false;

    void update(bool fit = false);
    void problem();
    void load(const string& file);
    void save(bool as = false, bool close = false);
    void write(const string& file, bool close);
    bool close();
    void spawn(const vector<string>& files = {});
    void choose();
    void resizePicture(bool scale);
    void colors();
    void copy(bool cut);
    void paste();
    void clear();
    void history(bool redo);
    void crop();
    void menus();
    void resetSelection();
    Image extract() const;
    bool place();

    float controlsHeight() const;
    Rect work() const;
    float factor() const;
    Rect display() const;
    void magnify(int direction, Point around);
    void constrain();
    Point position(Point p) const;
    Rect control(int i) const;
    int hit(Point p) const;
    void chooseTool(Tool t);
    void apply(int i);
    void shape(Painter& p, Point a, Point b);
    void brush(Point a, Point b);
    void drawControls(Painter& p);
    void drawCanvas(Painter& p);
    void addText(Point at);

public:
    explicit Studio(Window* w);
    void show(const string& file);
    void paint(Painter& p) override;
    void arrange() override { constrain(); }
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    bool keyDown(const KeyEvent& e) override;
    bool scroll(const ScrollEvent& e) override;
    Cursor cursorAt(Point p) override;
    int dragOver(const DragEvent& e) override;
    int dropped(const DragEvent& e) override;
};
}  // namespace paint
