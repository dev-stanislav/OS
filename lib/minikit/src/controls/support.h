// Shared by the implementations of the controls.
#pragma once

#include <minikit/window.h>

#include <cmath>

namespace mk {

// Baseline of a line of text centred in the rectangle, on a whole unit.
inline float centeredBaseline(Rect r, const Font& f)
{
    gfx_font_metrics m = gfx_font_measure(f.face(), f.size);
    return std::round(r.y + (r.h - m.ascent - m.descent) / 2 + m.ascent);
}
// Space or Enter without modifiers: the keys that press a control.
inline bool pressKey(const KeyEvent& e)
{
    return e.is(KEY_SPACE) || e.is(KEY_ENTER) || e.is(KEY_KPENTER);
}
// Background of a bezelled control in its state.
Color controlFill(const View& v, bool pressed);
// Bezel: soft contact shadow, fill and hairline.  Used by buttons and pop-ups.
void drawBezel(Painter& p, Rect r, float radius, Color fill, bool enabled);
// Text field, stepper, search field.
void drawField(Painter& p, const View& v, Rect r, bool error);

}  // namespace mk
