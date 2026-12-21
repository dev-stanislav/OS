// The numbers of docs/DESIGN.md that the window server draws with.
#pragma once

#include <cstdint>

#include <luma/protocol.h>

#include "util.h"

namespace ws::design {

// --- Elevation (section 5): y offset, blur, opacity in percent; wide layer first.
struct ShadowLayer { int y, blur, light, dark; };
struct ShadowStyle { ShadowLayer layer[2]; int layers; };
enum Shadow : uint8_t { ShadowNone, ShadowActive, ShadowInactive, ShadowMenu, ShadowDock,
                        ShadowTooltip, ShadowCount };
inline constexpr ShadowStyle kShadows[ShadowCount] = {
    {{{0, 0, 0, 0}, {0, 0, 0, 0}}, 0},
    {{{20, 48, 30, 56}, {4, 12, 14, 30}}, 2},
    {{{8, 24, 18, 40}, {2, 6, 10, 22}}, 2},
    {{{10, 28, 22, 46}, {2, 6, 12, 26}}, 2},
    {{{8, 28, 20, 36}, {0, 0, 0, 0}}, 1},
    {{{4, 12, 20, 36}, {0, 0, 0, 0}}, 1},
};
inline constexpr uint32_t kShadowLight = 0x18120a, kShadowDark = 0x000000;
// One-pixel outline outside every floating surface (section 4).
inline constexpr int kOutlineLight = 18, kOutlineDark = 60;     // percent

// --- Materials (section 6): Gaussian sigma, saturation, tint, opaque fallback.
struct MaterialStyle {
    int sigma;
    float saturation;
    uint32_t tintLight, tintDark;       // 0xAARRGGBB, not premultiplied
    uint32_t solidLight, solidDark;     // transparency off, moving windows
};
inline constexpr MaterialStyle kMaterials[] = {
    {0, 1.0f, 0, 0, 0, 0},                                              // NONE
    {36, 1.3f, 0xdbeae8e3, 0xdb2c2a28, 0xffeae8e3, 0xff2c2a28},         // SIDEBAR  0.86
    {36, 1.3f, 0xdbfbfaf8, 0xdb32302d, 0xfffbfaf8, 0xff32302d},         // TITLEBAR (toolbar)
    {30, 1.5f, 0xe0fbfaf8, 0xdb33312e, 0xfffbfaf8, 0xff33312e},         // MENU     0.88 / 0.86
    {24, 1.4f, 0xb8faf8f5, 0x9e201f1d, 0xfffbfaf8, 0xff32302d},         // PANEL = menu-bar
    {24, 1.4f, 0x8cf6f3ee, 0x8c2b2927, 0xfff4f3f0, 0xff262523},         // DOCK     0.55
    {36, 1.5f, 0xccf4f2ee, 0xc7282624, 0xfff4f3f0, 0xff262523},         // OVERLAY = panel
    {36, 1.5f, 0xccf4f2ee, 0xc7282624, 0xfff4f3f0, 0xff262523},         // HUD = panel
};
inline constexpr int kMaterialKinds = sizeof(kMaterials) / sizeof(kMaterials[0]);

// --- Motion (section 7), milliseconds.
inline constexpr int kOpenMs = 180, kCloseMs = 120, kMinimizeMs = 260, kRestoreMs = 240;
inline constexpr int kGeometryMs = 200, kMenuOpenMs = 90, kMenuCloseMs = 70;
inline constexpr int kOverlayOpenMs = 200, kOverlayCloseMs = 140;
inline constexpr int kNotificationOpenMs = 260, kNotificationCloseMs = 160;
inline constexpr int kReducedMs = 100, kThemeFadeMs = 240;
inline constexpr int kWorkspaceMs = 320, kOverviewMs = 260, kSnapPreviewMs = 120;
inline constexpr float kOpenScale = 0.96f, kCloseScale = 0.97f;

// --- Windows (section 8).
inline constexpr int kResizeOutside = 5, kResizeInside = 3, kResizeCorner = 14;
inline constexpr int kCascadeStep = 24;
inline constexpr int kMinVisible = 64;          // part of a window that must stay reachable
inline constexpr int kTitleReach = 38;          // height of the strip that must stay reachable

// Accent `tide`: snap preview, overview highlight.
inline constexpr uint32_t kAccentLight = 0x0b6e84, kAccentDark = 0x1a7d93;
// What shows where no desktop window is: the darkest tone of the default wallpaper.
inline constexpr uint32_t kBackdrop = 0xff0c242d;

}  // namespace ws::design
