// The colour picker: a small floating window, one for the whole application.
#include <cmath>
#include <cstdlib>

#include "../core/theme.h"
#include "../core/tokens.h"
#include "dialogs.h"

namespace mk {

namespace {

struct Hsv { float h = 0, s = 0, v = 0; };      // each 0..1

Hsv toHsv(Color c)
{
    float r = static_cast<float>(c >> 16 & 255) / 255, g = static_cast<float>(c >> 8 & 255) / 255,
          b = static_cast<float>(c & 255) / 255;
    float high = std::max(r, std::max(g, b)), low = std::min(r, std::min(g, b)), d = high - low;
    Hsv out;
    out.v = high;
    out.s = high > 0 ? d / high : 0;
    if (d > 0) {
        float h = high == r ? (g - b) / d : high == g ? 2 + (b - r) / d : 4 + (r - g) / d;
        out.h = (h < 0 ? h + 6 : h) / 6;
    }
    return out;
}
Color toColor(Hsv c)
{
    auto channel = [&](float n) {
        float k = std::fmod(n + c.h * 6, 6.0f);
        float f = c.v - c.v * c.s * std::max(0.0f, std::min(std::min(k, 4 - k), 1.0f));
        return static_cast<uint32_t>(std::lround(std::clamp(f, 0.0f, 1.0f) * 255));
    };
    return 0xff000000u | channel(5) << 16 | channel(3) << 8 | channel(1);
}

// Saturation to the right, brightness upwards.
class ShadeField : public View {
public:
    ShadeField() { focusable = true; clickFocus = false; name = "shade"; cursor = Cursor::Crosshair; }
    Hsv value;
    std::function<void()> onChange;
    Size measure(Size) override { return {232, 148}; }
    void paint(Painter& p) override
    {
        Rect r = bounds();
        const float radius = theme().radius;
        p.fill(r, radius, toColor({value.h, 1, 1}));
        horizontal(p, r, radius, 0xffffffffu, 0x00ffffffu);
        p.gradient(r, radius, 0x00000000u, 0xff000000u);
        p.stroke(r, radius, 1, theme().separator);
        Point at = {r.w * value.s, r.h * (1 - value.v)};
        at.x = std::clamp(at.x, 7.0f, r.w - 7);
        at.y = std::clamp(at.y, 7.0f, r.h - 7);
        p.circle(at, 8, 0x40000000u);
        p.circle(at, 7, 0xffffffffu);
        p.circle(at, 5, toColor(value));
        if (focusRingVisible()) p.focusRing(r, radius);
    }
    bool mouseDown(const MouseEvent& e) override
    {
        if (e.button != 1) return false;
        mouseDrag(e);
        return true;
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if (bounds().empty()) return;
        set(e.pos.x / bounds().w, 1 - e.pos.y / bounds().h);
    }
    bool keyDown(const KeyEvent& e) override
    {
        float step = e.mods.shift ? 0.1f : 0.01f;
        if (e.code == KEY_LEFT) set(value.s - step, value.v);
        else if (e.code == KEY_RIGHT) set(value.s + step, value.v);
        else if (e.code == KEY_UP) set(value.s, value.v + step);
        else if (e.code == KEY_DOWN) set(value.s, value.v - step);
        else return false;
        return true;
    }
    std::string accessibleText() const override { return tr("Saturation and brightness"); }
    static void horizontal(Painter& p, Rect r, float radius, Color left, Color right)
    {
        gfx_path* path = gfx_path_create();
        if (!path) return;
        if (radius > 0) gfx_path_rrect(path, {r.x, r.y, r.w, r.h}, radius);
        else gfx_path_rect(path, {r.x, r.y, r.w, r.h});
        gfx_paint paint = gfx_paint_linear(r.x, r.y, left, r.x + r.w, r.y, right);
        gfx_fill_path(p.canvas(), path, &paint, GFX_NONZERO);
        gfx_path_destroy(path);
    }
private:
    void set(float s, float v)
    {
        value.s = std::clamp(s, 0.0f, 1.0f);
        value.v = std::clamp(v, 0.0f, 1.0f);
        invalidate();
        if (onChange) onChange();
    }
};

class HueBar : public View {
public:
    HueBar() { focusable = true; clickFocus = false; name = "hue"; }
    float hue = 0;
    std::function<void()> onChange;
    Size measure(Size) override { return {232, 16}; }
    void paint(Painter& p) override
    {
        Rect bar = {0, 2, bounds().w, 12};
        p.save();
        p.clip(bar, 6);
        for (int i = 0; i < 6; i++) {
            float w = bar.w / 6, x = bar.x + w * static_cast<float>(i);
            // One pixel of overlap hides the seams of the anti-aliasing.
            ShadeField::horizontal(p, {x, bar.y, w + (i < 5 ? 1 : 0), bar.h}, 0,
                                   toColor({static_cast<float>(i) / 6, 1, 1}), toColor({static_cast<float>(i + 1) / 6, 1, 1}));
        }
        p.restore();
        p.stroke(bar, 6, 1, theme().separator);
        Point at = {std::clamp(bar.w * hue, 8.0f, bar.w - 8), 8};
        p.circle(at, 9, 0x40000000u);
        p.circle(at, 8, 0xffffffffu);
        p.circle(at, 6, toColor({hue, 1, 1}));
        if (focusRingVisible()) p.focusRing(bar, 6);
    }
    bool mouseDown(const MouseEvent& e) override
    {
        if (e.button != 1) return false;
        mouseDrag(e);
        return true;
    }
    void mouseDrag(const MouseEvent& e) override { if (bounds().w > 0) set(e.pos.x / bounds().w); }
    bool keyDown(const KeyEvent& e) override
    {
        float step = e.mods.shift ? 0.1f : 1.0f / 360;
        if (e.code == KEY_LEFT || e.code == KEY_DOWN) set(hue - step);
        else if (e.code == KEY_RIGHT || e.code == KEY_UP) set(hue + step);
        else return false;
        return true;
    }
    std::string accessibleText() const override { return tr("Hue"); }
private:
    void set(float v)
    {
        hue = std::clamp(v, 0.0f, 0.9999f);
        invalidate();
        if (onChange) onChange();
    }
};

// Ready-made colours.
class Swatches : public View {
public:
    Swatches()
    {
        focusable = true;
        clickFocus = false;
        name = "swatches";
        for (const tokens::Accent& a : tokens::accents) colors_.push_back(a.light.fill);
        for (int i = 0; i < 8; i++) {
            uint32_t v = static_cast<uint32_t>(i * 255 / 7);
            colors_.push_back(0xff000000u | v << 16 | v << 8 | v);
        }
    }
    std::function<void(Color)> onPick;
    Color current = 0;
    Size measure(Size available) override
    {
        return {std::min(available.w, 232.0f), static_cast<float>((colors_.size() + 7) / 8) * 28 - 6};
    }
    void paint(Painter& p) override
    {
        for (size_t i = 0; i < colors_.size(); i++) {
            Rect r = cell(static_cast<int>(i));
            p.fill(r, 6, colors_[i]);
            p.stroke(r, 6, 1, theme().separator);
            if (colors_[i] == current) p.stroke(r.inset(-3), 9, 2, theme().accentText);
            else if (focusRingVisible() && static_cast<int>(i) == at_) p.focusRing(r, 6);
        }
    }
    bool mouseDown(const MouseEvent& e) override
    {
        for (size_t i = 0; i < colors_.size(); i++)
            if (cell(static_cast<int>(i)).contains(e.pos)) pick(static_cast<int>(i));
        return true;
    }
    bool keyDown(const KeyEvent& e) override
    {
        int n = static_cast<int>(colors_.size()), to = at_;
        if (e.code == KEY_LEFT) to--;
        else if (e.code == KEY_RIGHT) to++;
        else if (e.code == KEY_UP) to -= 8;
        else if (e.code == KEY_DOWN) to += 8;
        else if (e.code == KEY_SPACE) { pick(at_); return true; }
        else return false;
        if (to >= 0 && to < n) at_ = to;
        invalidate();
        return true;
    }
    std::string accessibleText() const override { return tr("Palette"); }
private:
    Rect cell(int i) const
    {
        float step = (bounds().w + 7) / 8;
        return {step * static_cast<float>(i % 8), 28 * static_cast<float>(i / 8), 22, 22};
    }
    void pick(int i)
    {
        at_ = i;
        if (onPick) onPick(colors_[static_cast<size_t>(i)]);
    }
    std::vector<Color> colors_;
    int at_ = 0;
};

class Sample : public View {
public:
    Color color = 0;
    Size measure(Size) override { return {44, 28}; }
    void paint(Painter& p) override
    {
        p.fill(bounds(), theme().radius, color);
        p.stroke(bounds(), theme().radius, 1, theme().separator);
    }
};

class ColorPanel : public VStack {
public:
    ColorPanel() : VStack(12, Insets(16))
    {
        shade_ = add<ShadeField>();
        hue_ = add<HueBar>();
        auto* row = add<HStack>(8.0f);
        sample_ = row->add<Sample>();
        hex_ = row->add<TextField>();
        hex_->layout.grow = 1;
        hex_->name = "hex";
        hex_->maxLength = 7;
        hex_->font = theme().mono;
        hex_->accepts = [](const std::string& s) {
            for (char c : s)
                if (c != '#' && !isxdigit(static_cast<unsigned char>(c))) return false;
            return true;
        };
        swatches_ = add<Swatches>();
        shade_->onChange = [this] { changed(true); };
        hue_->onChange = [this] {
            shade_->value.h = hue_->hue;
            shade_->invalidate();
            changed(true);
        };
        hex_->onChange = [this](const std::string& s) {
            Color c;
            if (!parse(s, &c)) return;
            show(c, false);
            report();
        };
        hex_->onEnd = [this] { changed(false); };
        hex_->onSubmit = [this](const std::string&) { changed(false); };
        swatches_->onPick = [this](Color c) {
            show(c, true);
            report();
        };
    }
    std::function<void(Color)> onColor;
    // Keeps the hue of greys, so that the field does not jump to red.
    void show(Color c, bool text)
    {
        Hsv v = toHsv(c);
        if (v.s > 0 && v.v > 0) hue_->hue = std::min(v.h, 0.9999f);
        v.h = hue_->hue;
        shade_->value = v;
        shade_->invalidate();
        hue_->invalidate();
        color_ = 0xff000000u | c;
        if (text) hex_->setText(base::format("#%06x", static_cast<unsigned>(color_ & 0xffffff)));
        sample_->color = swatches_->current = color_;
        sample_->invalidate();
        swatches_->invalidate();
    }
private:
    static bool parse(const std::string& text, Color* out)
    {
        std::string s = text[0] == '#' ? text.substr(1) : text;
        if (s.size() == 3) s = {s[0], s[0], s[1], s[1], s[2], s[2]};
        if (s.size() != 6 || s.find('#') != std::string::npos) return false;
        *out = 0xff000000u | static_cast<Color>(strtoul(s.c_str(), nullptr, 16));
        return true;
    }
    void changed(bool tell)
    {
        if (tell) color_ = toColor(shade_->value);
        hex_->setText(base::format("#%06x", static_cast<unsigned>(color_ & 0xffffff)));
        sample_->color = swatches_->current = color_;
        sample_->invalidate();
        swatches_->invalidate();
        if (tell) report();
    }
    void report()
    {
        std::function<void(Color)> f = onColor;
        if (f) f(color_);
    }
    ShadeField* shade_;
    HueBar* hue_;
    Sample* sample_;
    TextField* hex_;
    Swatches* swatches_;
    Color color_ = 0;
};

}  // namespace

void showColorPicker(Window* parent, Color initial, std::function<void(Color)> changed)
{
    static uint32_t open;
    static ColorPanel* panel;
    Window* w = nullptr;
    if (Window::Private* p = findWindow(open); p && !p->closing) {
        // Another colour well takes over the picker.
        w = p->window;
        panel->onColor = nullptr;
    } else {
        WindowOptions o;
        o.title = tr("Colour");
        o.size = {};
        o.minSize = {264, 100};
        o.style = WindowStyle::Dialog;
        o.resizable = false;
        w = Window::create(std::move(o));
        w->d->kind = LUMA_KIND_UTILITY;
        w->d->escapeCloses = true;
        open = w->d->id;
        panel = w->setContent<ColorPanel>();
    }
    if (parent && parent != w) w->d->setParent(parent->d);
    panel->show(initial, true);
    panel->onColor = std::move(changed);
    if (w->isVisible()) w->activate();
    else w->show();
}

}  // namespace mk
