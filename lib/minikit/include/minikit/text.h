// Text input.
#pragma once

#include <minikit/controls.h>

namespace mk {

class TextField : public View {
public:
    explicit TextField(std::string text = "", std::string placeholder = "");
    ~TextField() override;
    const std::string& text() const { return text_; }
    void setText(std::string text);             // does not call onChange
    std::string placeholder;
    bool secure = false;                        // password dots, no copying
    bool clearButton = false;
    bool inlineFocus = true;                   // off when the parent paints a focus ring
    bool plain = false;                         // no border (inline editing)
    bool toolbar = false;                       // tinted, no line until focused
    Icon icon;
    Font font = theme().body;
    int maxLength = 0;                          // characters, 0 = unlimited
    std::string error;                          // red border; see setError()
    void setError(std::string reason);          // also shows the reason below, "" = none
    std::function<void(const std::string&)> onChange, onSubmit;     // Enter
    std::function<bool(const std::string& inserted)> accepts;       // filter typing
    std::function<bool(const KeyEvent&)> onKey; // before the field; true = handled
    std::function<void()> onEnd;                // focus lost
    std::function<void()> onCancel;             // Escape
    void selectAll();
    void select(int start, int end);            // byte offsets
    int selectionStart() const { return std::min(caret_, anchor_); }
    int selectionEnd() const { return std::max(caret_, anchor_); }
    void insert(std::string_view text);         // replaces the selection, calls onChange
    void cut();                                 // nothing happens in secure fields
    void copy();
    void paste();
    void undo();
    void redo();
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    void selectStem();                          // "name" of "name.txt"
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    void mouseEnter() override { invalidate(); }
    bool keyDown(const KeyEvent& e) override;
    bool contextMenuAt(Point p) override;
    void focusChanged(bool focused) override;
    void themeChanged() override;
    Cursor cursorAt(Point p) override;
    std::string accessibleText() const override;        // never the text of a secure field
    const char* role() const override { return "textfield"; }
    std::string accessibleValue() const override { return secure ? "" : text_; }
private:
    struct State { std::string text; int caret, anchor; };
    enum class Step { None, Typing, Deleting, Other };
    std::string shown() const;                  // what is drawn (dots when secure)
    int toShown(int offset) const;
    int fromShown(int offset) const;
    float fieldHeight() const;
    Rect fieldRect() const;                     // without the reason of an error
    Rect textRect() const;
    Rect clearRect() const;
    Rect caretRect() const;
    int offsetAt(float x) const;
    void moveTo(int caret, bool extend);
    bool change(int start, int end, std::string_view inserted, Step step);
    void restore(std::vector<State>& from, std::vector<State>& to);
    void showCaret();
    void restartBlink();
    std::string text_;
    int caret_ = 0, anchor_ = 0;
    float scroll_ = 0, fontScale_ = theme().textScale;
    std::vector<State> undo_, redo_;
    Step lastStep_ = Step::None;
    int blinkTimer_ = 0, clicks_ = 0, wordStart_ = 0, wordEnd_ = 0;
    bool caretOn_ = false, clearHot_ = false, clearPressed_ = false;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);     // for clipboard answers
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

    // One undoable edit; typing is merged into groups.  An empty edit
    // (start == end, no text) only ends the current group.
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
    // Forwards: the first match starting at or after `from`; backwards: the last
    // one ending at or before it.
    size_t find(std::string_view needle, size_t from, FindOptions options) const;
    // (start, removed bytes, inserted bytes), after every change.  onEdit is for
    // the application; views register themselves, so a document may be shown in
    // several.
    using EditCallback = std::function<void(size_t, size_t, size_t)>;
    EditCallback onEdit;
    int observe(EditCallback callback);         // returns an id
    void unobserve(int id);
private:
    struct Impl;
    void notify(size_t start, size_t removed, size_t inserted);
    std::unique_ptr<Impl> impl_;
};

// Multi-line editor on a TextDocument; fast for files of several megabytes.
// Lines are measured when they are first seen; until then their height is an
// estimate.  Lines of more than 10000 bytes are wrapped even without `wrap`.
class TextView : public View {
public:
    explicit TextView(std::shared_ptr<TextDocument> document = nullptr);
    ~TextView() override;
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
    void insert(std::string_view text);         // replaces the selection, even if readOnly
    void cut();
    void copy();
    void paste();
    void undo();
    void redo();
    void selectAll();
    bool findNext(const std::string& needle, TextDocument::FindOptions options);
    // Returns -1 without editing if the resulting document would exceed maxBytes.
    int replaceAll(const std::string& needle, const std::string& replacement, TextDocument::FindOptions options,
                   size_t maxBytes = static_cast<size_t>(-1));
    void setHighlight(const std::string& needle, bool matchCase = false);  // "" = none
    void scrollToLine(int line);

    Size measure(Size available) override;
    void arrange() override;
    void paint(Painter& p) override;
    void paintOver(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    bool scroll(const ScrollEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    bool contextMenuAt(Point p) override;
    void focusChanged(bool focused) override;
    void themeChanged() override;
    Cursor cursorAt(Point p) override;
    Rect caretRect() const;                     // in the view, for popups at the caret
    int dragOver(const DragEvent& e) override;
    void dragLeave() override;
    int dropped(const DragEvent& e) override;
    const char* role() const override { return "textarea"; }
    std::string accessibleText() const override;        // the first 16 KiB
private:
    struct Impl;
    std::shared_ptr<TextDocument> document_;
    std::unique_ptr<Impl> impl_;
    size_t caret_ = 0, anchor_ = 0;
};

}  // namespace mk
