// What controls tell tests and assistive programs about themselves.
#include <minikit/minikit.h>

#include <cmath>
#include <cstdio>

#include "../text/unicode.h"

namespace mk {

static std::string number(double v)
{
    char text[40];
    snprintf(text, sizeof(text), "%.6g", v);
    return text;
}

std::string Slider::accessibleValue() const { return number(value_); }
std::string ProgressBar::accessibleValue() const { return value_ < 0 ? "" : number(std::round(value_ * 1000) / 1000); }
std::string ColorWell::accessibleValue() const
{
    char text[12];
    snprintf(text, sizeof(text), "#%06x", static_cast<unsigned>(color_ & 0xffffff));
    return text;
}
std::string TextView::accessibleText() const
{
    std::string text = document_->text();
    if (text.size() <= 16384) return text;
    size_t end = 16384;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) end--;
    return text.substr(0, end);
}

std::vector<View::Part> RadioGroup::accessibleParts() const
{
    std::vector<Part> parts;
    float y = 0;
    for (size_t i = 0; i < options_.size(); i++, y += rowHeight())
        parts.push_back({"radio", options_[i], {0, y, bounds().w, rowHeight()}, static_cast<int>(i) == selected_, true});
    return parts;
}
std::vector<View::Part> SegmentedControl::accessibleParts() const
{
    std::vector<Part> parts;
    std::vector<Rect> places = rects();
    for (size_t i = 0; i < segments_.size() && i < places.size(); i++)
        parts.push_back({"segment", segments_[i].title.empty() ? segments_[i].tooltip : segments_[i].title, places[i],
                         static_cast<int>(i) == selected_, true});
    return parts;
}
std::vector<View::Part> Stepper::accessibleParts() const
{
    return {{"button", "-", button(-1), false, value_ > min_}, {"button", "+", button(1), false, value_ < max_}};
}
std::vector<View::Part> TabBar::accessibleParts() const
{
    std::vector<Part> parts;
    if (bounds().h <= 0) return parts;
    for (size_t i = 0; i < tabs_.size(); i++)
        parts.push_back({"tab", tabs_[i].title, tabRect(i), tabs_[i].id == selected_, true});
    if (showAddButton) parts.push_back({"button", base::tr("New Tab"), addRect(), false, true});
    return parts;
}

// Items are in reading order, so the visible ones are found by bisection.
std::vector<View::Part> Collection::accessibleParts() const
{
    std::vector<Part> parts;
    int low = 0, high = itemCount();
    while (low < high) {
        int middle = low + (high - low) / 2;
        if (itemRect(middle).bottom() > 0) high = middle;
        else low = middle + 1;
    }
    for (int i = low, count = itemCount(); i < count; i++) {
        Rect r = itemRect(i);
        if (r.y >= bounds().h) break;
        parts.push_back({"item", itemText(i), r, selected_.count(i) > 0, true});
    }
    return parts;
}

}  // namespace mk
