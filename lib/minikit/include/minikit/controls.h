// Standard controls.  Every control works with the keyboard (Tab, Space, Enter,
// arrows), shows a focus ring for keyboard focus, and has hover, pressed and
// disabled states.
#pragma once

#include <minikit/containers.h>

namespace mk {

class Label : public View {
public:
    // Fonts and colours taken from theme() follow it when the theme changes.
    explicit Label(std::string text = "", Font font = theme().body, Color color = 0);
    void setText(std::string text);
    const std::string& text() const { return text_; }
    void setColor(Color c);                     // 0 = theme().text
    void setFont(Font f);
    TextAlign align = TextAlign::Left;
    bool wrap = false, middleEllipsis = false, secondary = false;
    int maxLines = 0;
    bool selectable = false;                    // text can be selected with the mouse and copied
    Size measure(Size available) override;
    void paint(Painter& p) override;
    std::string accessibleText() const override { return text_; }
    const char* role() const override { return "text"; }
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    bool contextMenuAt(Point p) override;
    void focusChanged(bool focused) override;
    Cursor cursorAt(Point) override { return selectable ? Cursor::Text : cursor; }
    void themeChanged() override;
private:
    bool boxed() const { return wrap || text_.find('\n') != std::string::npos; }
    std::vector<gfx_text_line> lines() const;
    float lineX(float width) const;
    int offsetAt(Point p) const;
    void copy() const;
    std::string text_;
    Font font_;
    Color color_;
    Color Theme::*role_ = nullptr;              // where color_ came from
    float fontScale_;
    int caret_ = 0, anchor_ = 0, clicks_ = 0, wordStart_ = 0, wordEnd_ = 0;
};

enum class ButtonStyle {
    Normal,
    Primary,            // accent, the default action of a dialog
    Danger,
    Plain,              // no background until hovered (toolbars)
    Link
};
class Button : public View {
public:
    explicit Button(std::string title = "", std::function<void()> action = {},
                    ButtonStyle style = ButtonStyle::Normal);
    Button(Icon icon, std::string tooltip, std::function<void()> action);   // Plain icon button
    void setTitle(std::string title);
    const std::string& title() const { return title_; }
    void setIcon(Icon icon);
    std::function<void()> onClick;
    ButtonStyle style;
    bool toggled = false;                       // drawn as active (toolbar toggles)
    bool small = false;
    float iconSize = 16;
    void click();                               // as if the user pressed it
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseEnter() override { invalidate(); }
    void mouseLeave() override { invalidate(); }
    bool keyDown(const KeyEvent& e) override;
    std::string accessibleText() const override { return title_.empty() ? tooltip : title_; }
    const char* role() const override { return "button"; }
    std::string accessibleValue() const override { return toggled ? "on" : ""; }
protected:
    std::string title_;
    Icon icon_;
    bool pressed_ = false, inside_ = false;     // held down; pointer still over it
};

class Checkbox : public View {
public:
    explicit Checkbox(std::string title = "", bool checked = false, std::function<void(bool)> changed = {});
    bool checked() const { return checked_; }
    void setChecked(bool v);                    // does not call onChange
    bool mixed = false;
    std::function<void(bool)> onChange;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseEnter() override { invalidate(); }
    void mouseLeave() override { invalidate(); }
    bool keyDown(const KeyEvent& e) override;
    std::string accessibleText() const override { return title_.empty() ? name : title_; }
    const char* role() const override { return "checkbox"; }
    std::string accessibleValue() const override { return mixed ? "mixed" : checked_ ? "on" : "off"; }
private:
    void toggle();
    std::string title_;
    bool checked_, pressed_ = false;
};
class RadioGroup : public View {                // vertical list of choices
public:
    RadioGroup(std::vector<std::string> options, int selected = 0, std::function<void(int)> changed = {});
    int selected() const { return selected_; }
    void select(int index);                     // does not call onChange
    std::function<void(int)> onChange;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    bool keyDown(const KeyEvent& e) override;
    const char* role() const override { return "radiogroup"; }
    std::vector<Part> accessibleParts() const override;
private:
    void choose(int index);
    float rowHeight() const;
    std::vector<std::string> options_;
    int selected_, hot_ = -1;
};
class Switch : public View {
public:
    explicit Switch(bool on = false, std::function<void(bool)> changed = {});
    bool on() const { return on_; }
    void setOn(bool v, bool animated = true);
    std::function<void(bool)> onChange;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseEnter() override { invalidate(); }
    void mouseLeave() override { invalidate(); }
    bool keyDown(const KeyEvent& e) override;
    const char* role() const override { return "switch"; }
    std::string accessibleValue() const override { return on_ ? "on" : "off"; }
private:
    void toggle();
    bool on_, pressed_ = false;
    float position_ = 0;
};
class Slider : public View {
public:
    Slider(double min = 0, double max = 100, double value = 0, std::function<void(double)> changed = {});
    double value() const { return value_; }
    void setValue(double v);
    double min, max, step = 0;                  // step 0 = continuous
    int ticks = 0;
    Icon minIcon, maxIcon;
    std::function<void(double)> onChange;       // while dragging
    std::function<void(double)> onCommit;       // when released
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    bool scroll(const ScrollEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    const char* role() const override { return "slider"; }
    std::string accessibleValue() const override;
private:
    Rect trackRect() const;
    double snapped(double v) const;
    void change(double v, bool commit);
    double value_;
    float grab_ = 0;
    bool dragging_ = false;
};
class ProgressBar : public View {
public:
    explicit ProgressBar(double value = 0);
    void setValue(double v);                    // 0..1, negative = indeterminate
    double value() const { return value_; }
    Size measure(Size available) override;
    void paint(Painter& p) override;
    void attached() override;
    const char* role() const override { return "progress"; }
    std::string accessibleValue() const override;
private:
    void run();
    double value_;
    float phase_ = 0;
};
class Spinner : public View {
public:
    explicit Spinner(float size = 20) : size_(size) {}
    Size measure(Size) override { return {size_, size_}; }
    void paint(Painter& p) override;
    void attached() override;
    const char* role() const override { return "busy"; }
private:
    void run();
    float size_, phase_ = 0;
};
// A button that shows the current choice and opens a menu of options.
class ComboBox : public View {
public:
    ComboBox(std::vector<std::string> options = {}, int selected = 0, std::function<void(int)> changed = {});
    void setOptions(std::vector<std::string> options, int selected = 0);
    const std::vector<std::string>& options() const { return options_; }
    int selected() const { return selected_; }
    void select(int index);                     // does not call onChange
    std::function<void(int)> onChange;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseEnter() override { invalidate(); }
    void mouseLeave() override { invalidate(); }
    bool keyDown(const KeyEvent& e) override;
    std::string accessibleText() const override;
    const char* role() const override { return "combobox"; }
private:
    void open();
    void choose(int index);
    std::vector<std::string> options_;
    int selected_;
    bool open_ = false;
};
class SegmentedControl : public View {
public:
    struct Segment { std::string title; Icon icon; std::string tooltip; };
    SegmentedControl(std::vector<Segment> segments, int selected = 0, std::function<void(int)> changed = {});
    int selected() const { return selected_; }
    void select(int index);                     // does not call onChange
    std::function<void(int)> onChange;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    bool keyDown(const KeyEvent& e) override;
    const char* role() const override { return "segments"; }
    std::vector<Part> accessibleParts() const override;
private:
    void choose(int index);
    float naturalWidth(const Segment& s) const;
    std::vector<Rect> rects() const;
    int segmentAt(Point p) const;
    std::vector<Segment> segments_;
    int selected_, hot_ = -1;
    float position_ = 0;
};
class Stepper : public View {                   // number field with -/+ buttons
public:
    Stepper(int min, int max, int value, std::function<void(int)> changed = {});
    ~Stepper() override;
    int value() const { return value_; }
    void setValue(int v);
    std::function<void(int)> onChange;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    bool scroll(const ScrollEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    void focusChanged(bool focused) override;
    const char* role() const override { return "stepper"; }
    std::string accessibleValue() const override { return std::to_string(value_); }
    std::vector<Part> accessibleParts() const override;
private:
    Rect button(int direction) const;
    int buttonAt(Point p) const;                // -1, 0, 1
    void change(int value);
    void commit();
    int min_, max_, value_, pressed_ = 0, hot_ = 0, timer_ = 0;
    std::string typed_;                         // digits not yet accepted
};
class ColorWell : public View {                 // opens the colour picker
public:
    explicit ColorWell(Color color, std::function<void(Color)> changed = {});
    Color color() const { return color_; }
    void setColor(Color c);
    std::function<void(Color)> onChange;
    Size measure(Size) override { return {44, 24}; }
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    const char* role() const override { return "colorwell"; }
    std::string accessibleValue() const override;
private:
    void open();
    Color color_;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);     // for the colour picker
};
class ImageView : public View {
public:
    explicit ImageView(Image image = {}) : image_(std::move(image)) {}
    explicit ImageView(Icon icon, float size = 32) : icon_(std::move(icon)), size_(size) {}
    void setImage(Image image);
    void setIcon(Icon icon);
    enum Mode { Fit, Fill, Stretch, Center } mode = Fit;
    float radius = 0;
    Color tint = 0;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    const char* role() const override { return name.empty() ? "" : "image"; }
private:
    Image image_;
    Icon icon_;
    float size_ = 32;
};
// Line or area chart of recent samples (Activity Monitor).
class GraphView : public View {
public:
    explicit GraphView(int capacity = 120, double max = 0 /* 0 = automatic */);
    int addSeries(std::string name, Color color, bool filled = true);
    void push(int series, double value);        // newest at the right
    double current(int series) const;
    std::function<std::string(double)> format;  // axis labels
    Size measure(Size) override { return {200, 80}; }
    void paint(Painter& p) override;
    const char* role() const override { return "graph"; }
private:
    struct Series { std::string name; Color color; bool filled; std::vector<double> samples; };
    std::vector<Series> series_;
    int capacity_;
    double max_;
};
// Icon, title, text and an optional button in the middle of an empty area.
class EmptyState : public VStack {
public:
    EmptyState(Icon icon, std::string title, std::string text = "", std::string button = "",
               std::function<void()> action = {});
};

}  // namespace mk
