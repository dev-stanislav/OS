// Shared by the implementations of the controls.
#pragma once

#include <minikit/window.h>

#include <cmath>

namespace mk {

// Space or Enter without modifiers: the keys that press a control.
inline bool pressKey(const KeyEvent& e)
{
    return !e.repeat && (e.is(KEY_SPACE) || e.is(KEY_ENTER) || e.is(KEY_KPENTER));
}
// Surface of buttons and pop-up buttons: contact shadow, fill, hairline.
void drawBezel(Painter& p, Rect r, float radius, Color fill, Color border, bool raised);
// Surface of everything that is typed into.
void drawField(Painter& p, const View& v, Rect r, bool error);
// The colour of a control follows the pointer in 80 ms, and back in 120.
void fadeHover(View* v, float* level, bool in);
// Repeats step(0..1) for as long as the view is shown in a window.
void loop(View* v, int ms, const char* key, std::function<void(float)> step);
// Index of the next text that starts with what was typed, from `from` on.
int findTyped(const std::string& typed, int from, int count, const std::function<std::string(int)>& text);

}  // namespace mk
