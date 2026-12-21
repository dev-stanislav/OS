// Views that arrange other views.
#pragma once

#include <minikit/view.h>

namespace mk {

// Children in a row or column.  Free space goes to children with layout.grow;
// without any, `justify` positions the group.
class Stack : public View {
public:
    Stack(Axis axis, float spacing = 8, Insets padding = {}) : axis(axis), spacing(spacing), padding(padding) {}
    Axis axis;
    float spacing;
    Insets padding;
    Align align = Align::Stretch;               // cross axis default for children
    Align justify = Align::Start;
    Color background = 0;                       // 0 = none
    float radius = 0;
    Size measure(Size available) override;
    void arrange() override;
    void paint(Painter& p) override;
};
class HStack : public Stack {
public:
    HStack(float spacing = 8, Insets padding = {}) : Stack(Axis::Horizontal, spacing, padding) { align = Align::Center; }
};
class VStack : public Stack {
public:
    VStack(float spacing = 8, Insets padding = {}) : Stack(Axis::Vertical, spacing, padding) {}
};
class Spacer : public View {
public:
    explicit Spacer(float fixed = -1);          // -1: takes free space
};
class Separator : public View {
public:
    explicit Separator(Axis axis = Axis::Horizontal) : axis(axis) {}
    Axis axis;
    Size measure(Size) override;
    void paint(Painter& p) override;
};
// Children on top of each other, each aligned by layout.align in both axes.
class ZStack : public View {
public:
    Size measure(Size available) override;
    void arrange() override;
};
// Equal-width columns, rows as high as needed.
class Grid : public View {
public:
    Grid(int columns, float spacing = 8, Insets padding = {}) : columns(columns), spacing(spacing), padding(padding) {}
    int columns;
    float spacing;
    Insets padding;
    Size measure(Size available) override;
    void arrange() override;
};
// Children wrap into lines, like words.
class Flow : public View {
public:
    explicit Flow(float spacing = 8) : spacing(spacing) {}
    float spacing;
    Size measure(Size available) override;
    void arrange() override;
};
// Rounded group with an optional heading, used in settings.
class Card : public Stack {
public:
    explicit Card(std::string heading = "", std::string footer = "");
    // A row "label ........ control" with a separator above all but the first.
    View* addRow(std::string label, std::unique_ptr<View> control, std::string detail = "",
                 Icon icon = {});
    template <class T, class... Args>
    T* row(std::string label, Args&&... args)
    {
        auto control = std::make_unique<T>(std::forward<Args>(args)...);
        T* raw = control.get();
        addRow(std::move(label), std::move(control));
        return raw;
    }
    std::string heading, footer;
    Size measure(Size available) override;
    void arrange() override;
    void paint(Painter& p) override;
};

// Overlay scroll bars appear while scrolling or hovering.  The content is the
// single child; it gets the full width unless `horizontal`.
class ScrollView : public View {
public:
    explicit ScrollView(std::unique_ptr<View> content = nullptr);
    template <class T, class... Args>
    T* setContent(Args&&... args)
    {
        auto v = std::make_unique<T>(std::forward<Args>(args)...);
        T* raw = v.get();
        setContentView(std::move(v));
        return raw;
    }
    void setContentView(std::unique_ptr<View> content);
    View* content() const;
    bool horizontal = false, vertical = true;
    Point offset() const { return offset_; }
    void scrollTo(Point offset, bool animated = false);
    void scrollToVisible(Rect contentRect);
    std::function<void()> onScrolled;
    Size measure(Size available) override;
    void arrange() override;
    void paintOver(Painter& p) override;
    bool scroll(const ScrollEvent& e) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    bool interceptsAt(Point p) const override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    void reveal(Rect r) override;
    float scrollStep = 20;                      // logical units per wheel line
private:
    void place();
    void flashBars();
    Rect bar(Axis axis, bool track = false) const;
    Size contentSize_;
    Point offset_, target_;
    int dragging_ = 0, hot_ = 0;
    uint64_t shownUntil_ = 0;
    bool fading_ = false;
    float grab_ = 0, barAlpha_ = 0;
};

// Two panes with a draggable divider.
class SplitView : public View {
public:
    explicit SplitView(Axis axis = Axis::Horizontal, float firstSize = 200);
    // Add exactly two children with add<T>().
    Axis axis;
    float firstSize, minFirst = 120, minSecond = 160;
    bool collapsed = false;                     // hides the first pane
    std::function<void(float)> onResize;
    Size measure(Size available) override;
    void arrange() override;
    void paintOver(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    Cursor cursorAt(Point p) override;
    bool interceptsAt(Point p) const override;
private:
    float first() const;                        // current size of the first pane
    float grab_ = 0;
};

// Shows one child at a time.
class Pages : public View {
public:
    int current() const { return current_; }
    void show(int index);                       // relayouts, keeps others alive
    Size measure(Size available) override;
    void arrange() override;
    View* addView(std::unique_ptr<View> child, int index = -1) override;
private:
    int current_ = 0;
};

// Document tabs (editor, terminal, browser, files).
class TabBar : public View {
public:
    struct Tab {
        std::string title;
        Icon icon;
        bool modified = false;
        int id = 0;
    };
    int addTab(std::string title, Icon icon = {});      // returns the id
    void removeTab(int id);
    void updateTab(int id, std::string title, bool modified = false);
    void select(int id);
    int selected() const { return selected_; }
    const std::vector<Tab>& tabs() const { return tabs_; }
    bool hideWhenSingle = true, showAddButton = true;
    std::function<void(int id)> onSelect, onClose;
    std::function<void()> onAdd;
    std::function<void()> onReorder;
    Size measure(Size) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    const char* role() const override { return "tabbar"; }
    std::vector<Part> accessibleParts() const override;
private:
    Rect tabRect(size_t index) const;
    Rect addRect() const;
    int hit(Point p, bool* close) const;        // id, -1 = add button, 0 = nothing
    std::vector<Tab> tabs_;
    int selected_ = 0, nextId_ = 1, hot_ = 0, pressed_ = 0;
    bool hotClose_ = false, pressedClose_ = false, dragging_ = false;
    float dragX_ = 0, grab_ = 0;
};

}  // namespace mk
