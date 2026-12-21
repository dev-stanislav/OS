// The colour tokens of docs/DESIGN.md.  The table of the design system is
// tools/assets/tokens.py; tests/host/minikit checks that both agree.
#pragma once

#include <cstdint>

namespace mk::tokens {

struct Role {
    const char* name;
    uint32_t light, dark;               // 0xAARRGGBB
};
inline constexpr Role roles[] = {
    {"window", 0xFFF4F3F0, 0xFF262523},
    {"content", 0xFFFFFFFF, 0xFF1C1B1A},
    {"content-alt", 0xFFF8F7F5, 0xFF222120},
    {"sidebar", 0xFFEAE8E3, 0xFF2C2A28},
    {"toolbar", 0xFFFBFAF8, 0xFF32302D},
    {"toolbar-inactive", 0xFFF4F3F0, 0xFF292826},
    {"card", 0xFFFFFFFF, 0xFF302E2B},
    {"control", 0xFFFFFFFF, 0xFF43403C},
    {"control-hover", 0xFFF6F4F0, 0xFF4D4A45},
    {"control-pressed", 0xFFE6E3DD, 0xFF383532},
    {"control-disabled", 0xFFF1EFEB, 0xFF302E2B},
    {"control-border", 0x3326231F, 0x1AFFFFFF},
    {"field", 0xFFFFFFFF, 0xFF1C1B1A},
    {"field-border", 0xFF8F897E, 0xFF837E75},
    {"track", 0x1F26231F, 0x24FFFFFF},
    {"hover", 0x0F26231F, 0x12FFFFFF},
    {"pressed", 0x1F26231F, 0x0AFFFFFF},
    {"separator", 0x1F26231F, 0x1AFFFFFF},
    {"separator-strong", 0x3326231F, 0x73000000},
    {"text", 0xFF26231F, 0xFFF2F0EC},
    {"text-secondary", 0xFF5F5A52, 0xFFB8B3A9},
    {"text-tertiary", 0xFF6E685F, 0xFF9C968B},
    {"text-disabled", 0xFFA8A298, 0xFF69655E},
    {"selection-inactive", 0xFFDCD9D3, 0xFF45423E},
    {"danger", 0xFFBE2F2A, 0xFFFF9387},
    {"danger-fill", 0xFFC2352F, 0xFFC8423A},
    {"warning", 0xFF8A5300, 0xFFF4B94F},
    {"success", 0xFF2A6E36, 0xFF7FCB8E},
    {"menu", 0xFFFBFAF8, 0xFF33312E},
    {"tooltip", 0xFF35322D, 0xFF4B4843},
    {"on-tooltip", 0xFFF7F5F1, 0xFFF7F5F1},
    {"on-accent", 0xFFFFFFFF, 0xFFFFFFFF},
    {"lumen", 0xFFF5A524, 0xFFFFB938},
    {"on-lumen", 0xFF2F2208, 0xFF2F2208},
    {"wallpaper-text", 0xFFFFFFFF, 0xFFFFFFFF},
};
enum RoleIndex {
    kWindow,
    kContent,
    kContentAlt,
    kSidebar,
    kToolbar,
    kToolbarInactive,
    kCard,
    kControl,
    kControlHover,
    kControlPressed,
    kControlDisabled,
    kControlBorder,
    kField,
    kFieldBorder,
    kTrack,
    kHover,
    kPressed,
    kSeparator,
    kSeparatorStrong,
    kText,
    kTextSecondary,
    kTextTertiary,
    kTextDisabled,
    kSelectionInactive,
    kDanger,
    kDangerFill,
    kWarning,
    kSuccess,
    kMenu,
    kTooltip,
    kOnTooltip,
    kOnAccent,
    kLumen,
    kOnLumen,
    kWallpaperText,
};

struct AccentTone {
    uint32_t fill, hover, pressed, text;
};
struct Accent {
    const char* name;
    AccentTone light, dark;
};
// The first one is the default.
inline constexpr Accent accents[] = {
    {"tide", {0xFF0B6E84, 0xFF095F73, 0xFF074F60, 0xFF0B6A7F},
     {0xFF1A7D93, 0xFF2289A0, 0xFF146779, 0xFF6CC6D8}},
    {"cobalt", {0xFF2C5DB0, 0xFF254F97, 0xFF1E417D, 0xFF2A59AA},
     {0xFF4272C4, 0xFF4A7ED6, 0xFF345DA3, 0xFF94B8F2}},
    {"iris", {0xFF5F4DA3, 0xFF52428E, 0xFF443676, 0xFF5C4A9F},
     {0xFF7561BC, 0xFF806CC8, 0xFF5F4E9C, 0xFFB9ABEB}},
    {"rose", {0xFFB4345A, 0xFF9C2C4D, 0xFF82243F, 0xFFAE3056},
     {0xFFC4486D, 0xFFCC5479, 0xFFA03857, 0xFFF2A0B7}},
    {"ember", {0xFFB84A18, 0xFFA04014, 0xFF873510, 0xFFAE4414},
     {0xFFBF5422, 0xFFC75C2A, 0xFFA24519, 0xFFF5A47C}},
    {"honey", {0xFF946000, 0xFF815400, 0xFF6D4700, 0xFF8A5900},
     {0xFF966405, 0xFF9C6A0A, 0xFF7D5203, 0xFFF0BE58}},
    {"moss", {0xFF3F7536, 0xFF36652E, 0xFF2D5526, 0xFF3B7032},
     {0xFF4A8040, 0xFF508745, 0xFF3C6A34, 0xFF96CC88}},
    {"graphite", {0xFF5B564E, 0xFF4D4942, 0xFF3F3B36, 0xFF57524B},
     {0xFF757067, 0xFF7B756C, 0xFF5D5952, 0xFFC9C4BA}},
};

}  // namespace mk::tokens
