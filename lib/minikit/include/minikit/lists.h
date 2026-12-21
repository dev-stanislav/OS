// Scrolling collections.  They draw only visible rows, so a list may have
// hundreds of thousands of items.  All of them support: arrow keys, Page
// Up/Down, Home/End, type-to-select, Ctrl and Shift selection, Enter and
// double click (activate), context menus on items and on the background, and
// drag and drop.
#pragma once

#include <minikit/text.h>

#include <set>

namespace mk {

enum class Selection { None, Single, Multiple };

class Collection : public View {
public:
    Selection selectionMode = Selection::Single;
    const std::set<int>& selected() const { return selected_; }
    int current() const { return current_; }            // focused item or -1
    void select(int index, bool extend = false, bool toggle = false);
    void setSelection(std::set<int> items);
    void clearSelection();
    virtual void reload() = 0;                          // data changed
    virtual void scrollToItem(int index) = 0;
    virtual int itemAt(Point p) const = 0;              // -1 = background
    virtual Rect itemRect(int index) const = 0;         // in the view
    virtual int itemCount() const = 0;

    std::function<void()> onSelect;                     // selection changed
    std::function<void(int index)> onActivate;          // double click, Enter
    std::function<Menu(int index)> itemMenu;            // -1 = background
    std::function<std::string(int index)> searchText;   // type-to-select
    std::function<bool(const KeyEvent&)> onKey;         // before the default handling
    // Dragging out and in.  Drop index -1 = background.
    std::function<DataBundle(const std::set<int>&)> dragData;
    int dragActions = DropCopy | DropMove;
    std::function<void(int action)> onDragged;
    std::function<int(int index, const DragEvent&)> canDrop;
    std::function<int(int index, const DragEvent&)> onDrop;
    // Replace the item's text by a field; done(false, ...) when cancelled.
    void editItem(int index, const std::string& text, bool selectStem,
                  std::function<void(bool ok, const std::string&)> done);
protected:
    virtual Rect editRect(int index) const { return itemRect(index); }
    std::set<int> selected_;
    int current_ = -1, anchor_ = -1, dropTarget_ = -2, hot_ = -1;
};

struct ListItem {
    std::string title, subtitle, detail;                // detail: right aligned
    Icon icon;
    bool header = false;                                // section title
    bool enabled = true;
    int tag = 0;
    std::string badge;
};
class ListView : public Collection {
public:
    ListView();
    ~ListView() override;
    void setItems(std::vector<ListItem> items);
    const std::vector<ListItem>& items() const;
    float rowHeight = 0;                                // 0 = from theme and subtitles
    float iconSize = 18;
    bool sidebar = false;                               // sidebar look (no background)
    bool separators = false, alternate = false;
    // Custom rows: set both.
    std::function<int()> count;
    std::function<void(Painter&, int index, Rect r, bool selected, bool focused)> drawRow;
    void reload() override;
    void scrollToItem(int index) override;
    int itemAt(Point p) const override;
    Rect itemRect(int index) const override;
    int itemCount() const override;
    Size measure(Size available) override;
    void arrange() override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    bool scroll(const ScrollEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    bool contextMenuAt(Point p) override;
    int dragOver(const DragEvent& e) override;
    void dragLeave() override;
    int dropped(const DragEvent& e) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct Column {
    std::string title;
    float width = 120, minWidth = 40;
    TextAlign align = TextAlign::Left;
    bool sortable = true, grow = false;
};
// Rows and columns with a header; with childCount/child it is also a tree
// (first column has disclosure triangles).
class TableView : public Collection {
public:
    TableView();
    ~TableView() override;
    void setColumns(std::vector<Column> columns);
    std::function<int()> count;
    std::function<std::string(int row, int column)> text;
    std::function<Icon(int row, int column)> icon;              // optional
    std::function<Color(int row, int column)> color;            // 0 = default
    std::function<void(Painter&, int row, int column, Rect r, bool selected)> drawCell; // optional
    int sortColumn() const;
    bool sortAscending() const;
    void setSort(int column, bool ascending);                   // no callback
    std::function<void(int column, bool ascending)> onSort;     // reorder, then reload()
    bool alternate = true, showHeader = true;
    float iconSize = 18;
    // Tree: indentation level and state of a row; toggled by the triangle.
    std::function<int(int row)> level;
    std::function<int(int row)> expandable;                     // 0 no, 1 closed, 2 open
    std::function<void(int row)> onToggle;
    void reload() override;
    void scrollToItem(int index) override;
    int itemAt(Point p) const override;
    Rect itemRect(int index) const override;
    int itemCount() const override;
    Size measure(Size available) override;
    void arrange() override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    bool scroll(const ScrollEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    bool contextMenuAt(Point p) override;
    Cursor cursorAt(Point p) override;
    int dragOver(const DragEvent& e) override;
    void dragLeave() override;
    int dropped(const DragEvent& e) override;
protected:
    Rect editRect(int index) const override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Icons in rows (files, launcher, photos), with a selection rectangle.
class GridView : public Collection {
public:
    GridView();
    ~GridView() override;
    struct Item {
        std::string title;
        Icon icon;
        Image thumbnail;                                // instead of the icon
        bool dimmed = false;                            // hidden or cut files
    };
    std::function<int()> count;
    std::function<Item(int index)> item;
    float iconSize = 64;
    Size cell{104, 104};
    bool lightText = false;                             // on dark backdrops
    void reload() override;
    void scrollToItem(int index) override;
    int itemAt(Point p) const override;
    Rect itemRect(int index) const override;
    int itemCount() const override;
    Size measure(Size available) override;
    void arrange() override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    bool scroll(const ScrollEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    bool contextMenuAt(Point p) override;
    int dragOver(const DragEvent& e) override;
    void dragLeave() override;
    int dropped(const DragEvent& e) override;
protected:
    Rect editRect(int index) const override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mk
