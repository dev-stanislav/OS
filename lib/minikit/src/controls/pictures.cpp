// ColorWell, ImageView, GraphView, EmptyState.
#include "support.h"

namespace mk {

// --- ColorWell --------------------------------------------------------------------------
ColorWell::ColorWell(Color color, std::function<void(Color)> changed) : onChange(std::move(changed)), color_(color)
{
    focusable = true;
}
void ColorWell::setColor(Color c)
{
    if (c == color_) return;
    color_ = c;
    invalidate();
}
void ColorWell::open()
{
    if (!enabled()) return;
    showColorPicker(window(), color_, [this, alive = std::weak_ptr<int>(alive_)](Color c) {
        if (alive.expired()) return;
        setColor(c);
        if (onChange) onChange(c);
    });
}
void ColorWell::paint(Painter& p)
{
    const Theme& t = theme();
    Rect r = bounds();
    p.save();
    if (!enabled()) p.opacity(0.4f);
    drawBezel(p, r, 6, t.control, t.controlBorder, enabled());
    Rect in = r.inset(3);
    if ((color_ >> 24) != 0xFF) {                   // transparency shows on a checkerboard
        p.save();
        p.clip(in, 4);
        p.fill(in, 0xFFFFFFFF);
        for (int y = 0; static_cast<float>(y) * 6 < in.h; y++)
            for (int x = y & 1; static_cast<float>(x) * 6 < in.w; x += 2)
                p.fill({in.x + static_cast<float>(x) * 6, in.y + static_cast<float>(y) * 6, 6, 6}, 0xFFC8C8C8);
        p.restore();
    }
    p.fill(in, 4, color_);
    p.stroke(in, 4, 1, t.separator);
    p.restore();
    if (focusRingVisible()) p.focusRing(r, 6);
}
bool ColorWell::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    open();
    return true;
}
bool ColorWell::keyDown(const KeyEvent& e)
{
    if (!pressKey(e)) return false;
    open();
    return true;
}

// --- ImageView ------------------------------------------------------------------------------
void ImageView::setImage(Image image)
{
    image_ = std::move(image);
    icon_ = {};
    relayout();
    invalidate();
}
void ImageView::setIcon(Icon icon)
{
    image_ = {};
    icon_ = std::move(icon);
    relayout();
    invalidate();
}
Size ImageView::measure(Size available)
{
    if (!image_) return {size_, size_};
    float w = static_cast<float>(image_.width()), h = static_cast<float>(image_.height());
    float k = std::min({1.0f, available.w / std::max(w, 1.0f), available.h / std::max(h, 1.0f)});
    return {std::ceil(w * k), std::ceil(h * k)};
}
void ImageView::paint(Painter& p)
{
    Rect b = bounds();
    if (icon_) {
        float s = mode == Stretch || mode == Fill ? std::min(b.w, b.h) : std::min({size_, b.w, b.h});
        p.icon(icon_, b.centered({s, s}), tint);
        return;
    }
    if (!image_) return;
    float w = static_cast<float>(image_.width()), h = static_cast<float>(image_.height());
    if (tint && w > 0 && h > 0) {
        float k = mode == Center ? 1 : mode == Fill ? std::max(b.w / w, b.h / h) : std::min(b.w / w, b.h / h);
        Rect r = mode == Stretch ? b : b.centered({w * k, h * k});
        p.save();
        p.clip(b, radius);
        gfx_draw_mask(p.canvas(), image_.surface(), {r.x, r.y, r.w, r.h}, tint);
        p.restore();
        return;
    }
    if (mode == Fit) {
        p.imageFit(image_, b, radius);
    } else if (mode == Fill) {
        p.imageFill(image_, b, radius);
    } else {
        p.save();
        p.clip(b, radius);
        p.image(image_, mode == Stretch ? b : b.centered({w, h}));
        p.restore();
    }
}

// --- GraphView -----------------------------------------------------------------------------------
GraphView::GraphView(int capacity, double max) : capacity_(std::max(capacity, 2)), max_(max) {}
int GraphView::addSeries(std::string name, Color color, bool filled)
{
    series_.push_back({std::move(name), color, filled, {}});
    return static_cast<int>(series_.size()) - 1;
}
void GraphView::push(int series, double value)
{
    if (series < 0 || series >= static_cast<int>(series_.size())) return;
    std::vector<double>& s = series_[static_cast<size_t>(series)].samples;
    if (static_cast<int>(s.size()) >= capacity_) s.erase(s.begin());
    s.push_back(value == value && value > 0 ? value : 0);
    invalidate();
}
double GraphView::current(int series) const
{
    if (series < 0 || series >= static_cast<int>(series_.size())) return 0;
    const std::vector<double>& s = series_[static_cast<size_t>(series)].samples;
    return s.empty() ? 0 : s.back();
}
// The next of 1, 2, 5, 10, 20 ...
static double niceCeiling(double v)
{
    if (!(v > 0) || v > 1e300) return 1;
    double power = std::pow(10, std::floor(std::log10(v)));
    for (double k : {1.0, 2.0, 5.0})
        if (v <= k * power * 1.0001) return k * power;
    return 10 * power;
}
void GraphView::paint(Painter& p)
{
    const Theme& t = theme();
    Rect r = bounds();
    double top = max_;
    if (top <= 0) {
        for (const Series& s : series_)
            for (double v : s.samples) top = std::max(top, v);
        top = niceCeiling(top);
    }
    for (int i = 0; i < 4; i++)                         // quarters
        p.hline(r.x, r.y + std::floor(r.h * static_cast<float>(i) / 4), r.w, t.separator);
    p.hline(r.x, r.bottom() - 1, r.w, t.separatorStrong);
    gfx_path* line = gfx_path_create();
    gfx_path* area = gfx_path_create();
    p.save();
    p.clip(r);
    for (const Series& s : series_) {
        size_t n = s.samples.size();
        if (n < 2 || !line || !area) continue;
        gfx_path_reset(line);
        gfx_path_reset(area);
        float dx = r.w / static_cast<float>(capacity_ - 1), first = r.right() - dx * static_cast<float>(n - 1);
        gfx_path_move(area, first, r.bottom());
        for (size_t i = 0; i < n; i++) {
            float x = first + dx * static_cast<float>(i);
            float y = r.bottom() - 1.5f - static_cast<float>(std::min(s.samples[i] / top, 1.0)) * (r.h - 3);
            if (i) gfx_path_line(line, x, y);
            else gfx_path_move(line, x, y);
            gfx_path_line(area, x, y);
        }
        gfx_path_line(area, r.right(), r.bottom());
        gfx_path_close(area);
        if (s.filled) {
            gfx_paint fill = gfx_paint_linear(0, r.y, gfx_with_alpha(s.color, 0.30f), 0,
                                              r.bottom(), gfx_with_alpha(s.color, 0.08f));
            gfx_fill_path(p.canvas(), area, &fill, GFX_NONZERO);
        }
        gfx_paint stroke = gfx_paint_color(s.color);
        gfx_stroke_path(p.canvas(), line, &stroke, 1.5f, GFX_CAP_ROUND, GFX_JOIN_ROUND);
    }
    p.restore();
    gfx_path_destroy(line);
    gfx_path_destroy(area);
    if (format && r.h >= 40) {
        std::string label = format(top);
        float w = t.caption.width(label);
        p.fill({r.x, r.y + 2, w + 8, t.caption.lineHeight()}, 3, gfx_with_alpha(t.content, 0.7f));
        p.text(label, {r.x + 4, r.y + 2, w + 1, t.caption.lineHeight()}, t.caption, t.textTertiary);
    }
}

// --- EmptyState ---------------------------------------------------------------------------------------
EmptyState::EmptyState(Icon icon, std::string title, std::string text, std::string button, std::function<void()> action)
    : VStack(6, 24)
{
    align = Align::Center;
    justify = Align::Center;
    if (icon) {
        bool symbol = icon.symbol();
        ImageView* picture = add<ImageView>(std::move(icon), symbol ? 40.0f : 64.0f);
        picture->layout.margin.bottom = 8;
        if (symbol) picture->tint = theme().textTertiary;
    }
    Label* heading = add<Label>(std::move(title), theme().headline);
    heading->align = TextAlign::Center;
    if (!text.empty()) {
        Label* body = add<Label>(std::move(text));
        body->secondary = body->wrap = true;
        body->align = TextAlign::Center;
        body->layout.maxWidth = 340;
    }
    if (!button.empty()) add<Button>(std::move(button), std::move(action))->layout.margin.top = 10;
}

}  // namespace mk
