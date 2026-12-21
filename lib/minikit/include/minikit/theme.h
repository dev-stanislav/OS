// Design tokens of docs/DESIGN.md, resolved for the current settings.
#pragma once

#include <minikit/types.h>

namespace mk {

enum class Weight { Regular, Medium, SemiBold, Bold };
struct Font {
    float size = 13;
    Weight weight = Weight::Regular;
    bool mono = false;
    gfx_font* face() const;             // shared, loaded once
    float lineHeight() const;
    float width(std::string_view text) const;
    Font with(Weight w) const { Font f = *this; f.weight = w; return f; }
    Font sized(float s) const { Font f = *this; f.size = s; return f; }
};

struct Theme {
    bool dark = false, highContrast = false, reduceMotion = false, reduceTransparency = false;
    float textScale = 1;

    // Surfaces
    Color window, content, sidebar, toolbar, card, menu, tooltip;
    // Text
    Color text, textSecondary, textTertiary, textDisabled, link;
    // Controls
    Color control, controlHover, controlPressed, controlDisabled, controlBorder;
    Color field, fieldBorder, track;
    // Lines and selection
    Color separator, border, rowHover, rowAlternate;
    Color selection, selectionInactive, selectionText;  // list rows with focus
    Color textSelection;                                // behind selected text
    // Accent and status
    Color accent, accentHover, accentPressed, onAccent, focusRing;
    Color danger, warning, success, info;
    Color shadow;

    Font body, bodyStrong, caption, headline, title, largeTitle, mono;

    // Metrics
    float controlHeight = 28, smallControlHeight = 22, rowHeight = 26;
    float radius = 7, cardRadius = 10, menuRadius = 9, windowRadius = 12;
    float titleBarHeight = 40, toolbarHeight = 52, menuBarHeight = 28;
    float spacing = 8, padding = 16;
};
const Theme& theme();
Color accentColor(const std::string& name, bool dark);  // for the settings pane
std::vector<std::string> accentNames();

}  // namespace mk
