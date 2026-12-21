// Standard controls.  Every control works with the keyboard (Tab, Space, Enter,
// arrows), shows a focus ring for keyboard focus, and has hover, pressed and
// disabled states.
#pragma once

#include <minikit/containers.h>

namespace mk {

class Label : public View {
public:
    explicit Label(std::string text = "", Font font = theme().body, Color color = 0);
    void setText(std::string text);
    const std::string& text() const { return text_; }
    void setColor(Color c);                     // 0 = theme().text
    void setFont(Font f);
    TextAlign align = TextAlign::Left;
    bool wrap = false, middleEllipsis = false, secondary = false;
    int maxLines = 0;
    bool selectable = false;                    // allows copying the text
    Size measure(Size available) override;
    void paint(Painter& p) override;
    std::string accessibleText() const override { return text_; }
private:
    std::string text_;
    Font font_;
    Color color_;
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
    float iconSize = 18;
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
protected:
    std::string title_;
    Icon icon_;
    bool pressed_ = false;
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
    bool keyDown(const KeyEvent& e) override;
private:
    std::string title_;
    bool checked_, pressed_ = false;
};
class RadioGroup : public View {                // vertical list of choices
public:
    RadioGroup(std::vector<std::string> options, int selected = 0, std::function<void(int)> changed = {});
    int selected() const { return selected_; }
    void select(int index);
    std::function<void(int)> onChange;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
private:
    std::vector<std::string> options_;
    int selected_;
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
    bool keyDown(const KeyEvent& e) override;
private:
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
private:
    double value_;
    bool dragging_ = false;
};
class ProgressBar : public View {
public:
    explicit ProgressBar(double value = 0) : value_(value) {}
    void setValue(double v);                    // 0..1, negative = indeterminate
    Size measure(Size available) override;
    void paint(Painter& p) override;
    void attached() override;
private:
    double value_;
    float phase_ = 0;
};
class Spinner : public View {
public:
    explicit Spinner(float size = 18) : size_(size) {}
    Size measure(Size) override { return {size_, size_}; }
    void paint(Painter& p) override;
    void attached() override;
private:
    float size_, phase_ = 0;
};
// A button that shows the current choice and opens a menu of options.
class ComboBox : public View {
public:
    ComboBox(std::vector<std::string> options = {}, int selected = 0, std::function<void(int)> changed = {});
    void setOptions(std::vector<std::string> options, int selected = 0);
    int selected() const { return selected_; }
    void select(int index);
    std::function<void(int)> onChange;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
private:
    void open();
    std::vector<std::string> options_;
    int selected_;
};
class SegmentedControl : public View {
public:
    struct Segment { std::string title; Icon icon; std::string tooltip; };
    SegmentedControl(std::vector<Segment> segments, int selected = 0, std::function<void(int)> changed = {});
    int selected() const { return selected_; }
    void select(int index);
    std::function<void(int)> onChange;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
private:
    std::vector<Segment> segments_;
    int selected_;
    float position_ = 0;
};
class Stepper : public View {                   // number field with -/+ buttons
public:
    Stepper(int min, int max, int value, std::function<void(int)> changed = {});
    int value() const { return value_; }
    void setValue(int v);
    std::function<void(int)> onChange;
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    bool scroll(const ScrollEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
private:
    int min_, max_, value_, pressed_ = 0;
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
private:
    Color color_;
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
