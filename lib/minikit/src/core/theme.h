// Loading and switching the theme.  Private to MiniKit.
#pragma once

#include <minikit/theme.h>

namespace mk {

struct ThemeSettings {
    std::string mode = "light", accent = "blue";
    bool reduceTransparency = false, reduceMotion = false, highContrast = false;
    float textScale = 1;
};
void applyTheme(const ThemeSettings& settings);         // replaces theme()
// Reads the "appearance" preferences; true when something changed.
bool reloadTheme();
bool sidebarMaterial();                                 // effects = high
int themeWatchFd();                                     // -1 = none
int msUntilThemeChange();                               // for mode = auto, -1 = never

// The scale of the screen; views are rounded to its pixels.
extern float layoutScale;
inline float snapToPixel(float v)
{
    return __builtin_floorf(v * layoutScale + 0.5f) / layoutScale;
}
inline float ceilToPixel(float v)
{
    return __builtin_ceilf(v * layoutScale - 0.01f) / layoutScale;
}

}  // namespace mk
