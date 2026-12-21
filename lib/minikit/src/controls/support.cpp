#include "support.h"

#include "../core/loop.h"
#include "../text/unicode.h"

namespace mk {

void drawBezel(Painter& p, Rect r, float radius, Color fill, Color border, bool raised)
{
    if (raised) p.fill(r.offset(0, 1), radius, theme().dark ? 0x33000000 : 0x1418120A);
    p.fill(r, radius, fill);
    if (border) p.stroke(r, radius, 1, border);
}

void drawField(Painter& p, const View& v, Rect r, bool error)
{
    const Theme& t = theme();
    bool on = v.enabled();
    p.fill(r, t.radius, on ? t.field : t.controlDisabled);
    if (!on) p.stroke(r, t.radius, 1, t.separator);
    else if (error) p.stroke(r, t.radius, 2, t.danger);
    else if (v.focused()) p.stroke(r, t.radius, 2, t.focusRing);
    else p.stroke(r, t.radius, 1, t.fieldBorder);
}

void fadeHover(View* v, float* level, bool in)
{
    float from = *level, to = in ? 1 : 0;
    animate(v, in ? 80 : 120, Easing::Linear, [v, level, from, to](float t) {
        *level = from + (to - from) * t;
        v->invalidate();
    }, {}, "hover");
}

static bool shown(const View* v)
{
    for (; v; v = v->parent())
        if (!v->visible()) return false;
    return true;
}
void loop(View* v, int ms, const char* key, std::function<void(float)> step)
{
    if (!v->window()) return;                   // attached() starts it again
    if (!shown(v)) {                            // look again later instead of drawing nothing
        ViewRef ref(v);
        startTimer(300, false, [ref, ms, key, step] {
            if (ref) loop(ref.get(), ms, key, step);
        });
        return;
    }
    animate(v, ms, Easing::Linear, step, [v, ms, key, step] { loop(v, ms, key, step); }, key);
}

int findTyped(const std::string& typed, int from, int count, const std::function<std::string(int)>& text)
{
    std::string key = utf::folded(typed);
    for (int i = 0; i < count; i++) {
        int at = (from + i) % count;
        if (utf::folded(text(at)).compare(0, key.size(), key) == 0) return at;
    }
    return -1;
}

}  // namespace mk
