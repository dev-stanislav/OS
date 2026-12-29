// Drawing inside View::paint().  Coordinates are local to the view.
#pragma once

#include <minikit/theme.h>

#include <string_view>

namespace mk {

// Shared, immutable pixels.
class Image {
public:
    Image() = default;
    explicit Image(gfx_surface* owned);                 // takes ownership
    static Image load(const std::string& path);         // empty on failure
    static Image decode(const void* data, size_t size);
    explicit operator bool() const { return surface_ != nullptr; }
    int width() const { return surface_ ? surface_->width : 0; }
    int height() const { return surface_ ? surface_->height : 0; }
    const gfx_surface* surface() const { return surface_.get(); }
private:
    std::shared_ptr<gfx_surface> surface_;
};

// A vector icon: "symbols/search" (tinted), "apps/files", "files/folder", or
// the path of an SVG or bitmap file.  Rendered sizes are cached.
class Icon {
public:
    Icon() = default;
    Icon(const char* name) : name_(name) {}
    Icon(std::string name) : name_(std::move(name)) {}
    static Icon forFile(const std::string& path, bool directory);
    explicit operator bool() const { return !name_.empty(); }
    const std::string& name() const { return name_; }
    bool symbol() const { return name_.rfind("symbols/", 0) == 0; }
private:
    std::string name_;
};

enum class TextAlign { Left, Center, Right };

class Painter {
public:
    explicit Painter(gfx_canvas* canvas) : c_(canvas) {}
    gfx_canvas* canvas() { return c_; }

    void fill(Rect r, Color color);
    void fill(Rect r, float radius, Color color);
    void stroke(Rect r, float radius, float width, Color color);    // inside the edge
    void gradient(Rect r, float radius, Color top, Color bottom);
    void circle(Point center, float radius, Color color);
    void line(Point a, Point b, float width, Color color);
    void hline(float x, float y, float w, Color color);             // crisp 1 pixel lines
    void vline(float x, float y, float h, Color color);
    void shadow(Rect r, float radius, float blur, float dy, Color color);
    void focusRing(Rect r, float radius);

    // Text vertically centred in `r`, shortened with an ellipsis.
    void text(std::string_view s, Rect r, const Font& font, Color color,
              TextAlign align = TextAlign::Left, bool middleEllipsis = false);
    // Baseline positioned, no clipping; returns the width.
    float textAt(std::string_view s, Point baseline, const Font& font, Color color);
    // Wrapped; returns the height used.
    float textBox(std::string_view s, Rect r, const Font& font, Color color,
                  TextAlign align = TextAlign::Left, int maxLines = 0);

    void icon(const Icon& icon, Rect r, Color tint = 0);            // 0: theme().text
    void image(const Image& image, Rect r);                         // stretched
    void bitmap(const uint32_t* pixels, int width, int height, Rect r); // opaque ARGB, nearest neighbour
    void imageFit(const Image& image, Rect r, float radius = 0);    // keeps the ratio
    void imageFill(const Image& image, Rect r, float radius = 0);

    void save();
    void restore();
    void clip(Rect r, float radius = 0);
    void translate(float dx, float dy);
    void scale(float factor);
    void opacity(float value);
    bool visible(Rect r) const;         // would drawing here change anything?
private:
    gfx_canvas* c_;
};
Size textSize(std::string_view s, const Font& font, float wrapWidth = 0);

}  // namespace mk
