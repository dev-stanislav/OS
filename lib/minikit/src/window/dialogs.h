// Building blocks of the standard dialogs.  Private to MiniKit.
#pragma once

#include <minikit/minikit.h>

#include "private.h"

namespace mk {

// An icon of the application, with a small mark in the corner.
class DialogIcon : public View {
public:
    explicit DialogIcon(Icon mark = {}, Color color = 0, float size = 44) : mark_(std::move(mark)), color_(color), size_(size) {}
    Size measure(Size) override { return {size_, size_}; }
    void paint(Painter& p) override;
private:
    Icon mark_;
    Color color_;
    float size_;
};

// A borderless dialog in the look of an alert: icon at the left, a column of
// text and controls, buttons at the lower right.
struct DialogParts {
    Window* window;
    VStack* column;
    HStack* buttons;
};
DialogParts makeDialog(const std::string& title, const std::string& message, Icon mark, Color color);
void openDialog(Window* parent, Window* dialog);
Icon applicationIcon();

}  // namespace mk
