// Text input.
#pragma once

#include <minikit/controls.h>

namespace mk {

class TextField : public View {
public:
    explicit TextField(std::string text = "", std::string placeholder = "");
    const std::string& text() const { return text_; }
    void setText(std::string text);             // does not call onChange
    std::string placeholder;
    bool secure = false;                        // password dots, no copying
    bool clearButton = false;
    bool plain = false;                         // no border (inline editing)
    Icon icon;
    Font font = theme().body;
    int maxLength = 0;                          // characters, 0 = unlimited
    std::string error;                          // shown as a red border + tooltip
    std::function<void(const std::string&)> onChange, onSubmit;     // Enter
    std::function<bool(const std::string& inserted)> accepts;       // filter typing
    std::function<bool(const KeyEvent&)> onKey; // before the field; true = handled
    std::function<void()> onEnd;                // focus lost
    std::function<void()> onCancel;             // Escape
    void selectAll();
    void select(int start, int end);            // byte offsets
    void selectStem();                          // "name" of "name.txt"
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    bool contextMenuAt(Point p) override;
    void focusChanged(bool focused) override;
    Cursor cursorAt(Point) override { return Cursor::Text; }
private:
    struct State { std::string text; int caret, anchor; };
    std::string text_;
    int caret_ = 0, anchor_ = 0;
    float scroll_ = 0;
    std::vector<State> undo_, redo_;
    uint64_t blink_ = 0;
};
class SearchField : public TextField {
public:
    explicit SearchField(std::string placeholder = "", std::function<void(const std::string&)> changed = {});
};

// Text with unlimited undo, independent of any view.  Positions are byte
// offsets; lines are numbered from 0 and separated by '\n'.
class TextDocument {
public:
    TextDocument();
    ~TextDocument();
    void setText(std::string_view text);        // clears the undo history
    std::string text() const;
    std::string text(size_t start, size_t end) const;
    size_t length() const;
    int lineCount() const;
    size_t lineStart(int line) const;
    size_t lineEnd(int line) const;             // before the newline
    int lineAt(size_t position) const;
    std::string lineText(int line) const;

    // One undoable edit; typing is merged into groups.
    void replace(size_t start, size_t end, std::string_view text, bool mergeable = false);
    void beginGroup();
    void endGroup();
    bool canUndo() const;
    bool canRedo() const;
    size_t undo();                              // returns the new caret position
    size_t redo();
    bool modified() const;                      // since markSaved()
    void markSaved();
    uint64_t version() const;                   // changes with every edit
    // Returns npos when not found.  Wraps around when asked.
    static constexpr size_t npos = static_cast<size_t>(-1);
    struct FindOptions { bool matchCase = false, wholeWord = false, backwards = false, wrap = true; };
    size_t find(std::string_view needle, size_t from, FindOptions options) const;
    // (start, removed bytes, inserted bytes)
    std::function<void(size_t, size_t, size_t)> onEdit;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Multi-line editor on a TextDocument; fast for files of several megabytes.
class TextView : public View {
public:
    explicit TextView(std::shared_ptr<TextDocument> document = nullptr);
    TextDocument& document() { return *document_; }
    std::string text() const { return document_->text(); }
    void setText(std::string_view text);
    Font font = theme().body;
    bool readOnly = false, wrap = true, lineNumbers = false, highlightLine = false;
    bool autoIndent = true, insertSpaces = false;
    int tabWidth = 4;
    Insets padding{12, 10};
    Color background = 0;                       // 0 = theme().content
    std::string placeholder;
    std::function<void()> onChange;             // text changed
    std::function<void()> onSelectionChange;    // caret moved
    // Colour spans of one line (byte columns); called for visible lines only.
    struct Span { int start, length; Color color; bool bold; };
    std::function<void(int line, const std::string& text, std::vector<Span>& out)> highlighter;

    size_t caret() const { return caret_; }
    size_t selectionStart() const { return caret_ < anchor_ ? caret_ : anchor_; }
    size_t selectionEnd() const { return caret_ < anchor_ ? anchor_ : caret_; }
    void select(size_t anchor, size_t caret);   // scrolls to the caret
    std::string selectedText() const;
    void insert(std::string_view text);         // replaces the selection
    void cut();
    void copy();
    void paste();
    void undo();
    void redo();
    void selectAll();
    bool findNext(const std::string& needle, TextDocument::FindOptions options);
    int replaceAll(const std::string& needle, const std::string& replacement, TextDocument::FindOptions options);
    void setHighlight(const std::string& needle);       // marks all matches, "" = none
    void scrollToLine(int line);

    Size measure(Size available) override;
    void arrange() override;
    void paint(Painter& p) override;
    void paintOver(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    bool scroll(const ScrollEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    bool contextMenuAt(Point p) override;
    void focusChanged(bool focused) override;
    Cursor cursorAt(Point p) override;
    int dragOver(const DragEvent& e) override;
    int dropped(const DragEvent& e) override;
private:
    struct Impl;
    std::shared_ptr<TextDocument> document_;
    std::unique_ptr<Impl> impl_;
    size_t caret_ = 0, anchor_ = 0;
};

}  // namespace mk
