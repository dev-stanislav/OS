#include "theme.h"

#include <base/files.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <base/system.h>

#include <ctime>

#include "tokens.h"

namespace mk {

float layoutScale = 1;

// --- Fonts -----------------------------------------------------------------------
namespace {

struct Faces {
    gfx_font* face[2][4] = {};          // [mono][weight]
};
gfx_font* loadFace(const char* file)
{
    return gfx_font_load(base::rootPath(std::string("/System/Library/Fonts/") + file).c_str());
}
const Faces& faces()
{
    static Faces* f = nullptr;
    if (f) return *f;
    f = new Faces;
    f->face[0][0] = loadFace("Inter-Regular.ttf");
    f->face[0][1] = loadFace("Inter-Medium.ttf");
    f->face[0][2] = loadFace("Inter-SemiBold.ttf");
    f->face[0][3] = loadFace("Inter-Bold.ttf");
    f->face[1][0] = loadFace("JetBrainsMono-Regular.ttf");
    f->face[1][3] = loadFace("JetBrainsMono-Bold.ttf");
    gfx_font* any = nullptr;
    for (auto& family : f->face)
        for (gfx_font* face : family)
            if (!any) any = face;
    if (!any) base::logError("no fonts in %s", base::rootPath("/System/Library/Fonts").c_str());
    for (auto& family : f->face)
        for (int w = 0; w < 4; w++)
            if (!family[w])
                family[w] = w == 1 && family[0] ? family[0] : w >= 2 && family[3] ? family[3]
                          : family[0] ? family[0] : any;
    // The two families complete each other (box drawing, arrows).
    if (f->face[0][0] && f->face[1][0] && f->face[0][0] != f->face[1][0])
        for (int w = 0; w < 4; w++) gfx_font_set_fallback(f->face[0][w], f->face[1][0]);
    return *f;
}

}  // namespace

gfx_font* Font::face() const { return faces().face[mono][static_cast<int>(weight)]; }
float Font::lineHeight() const
{
    // The type scale of the design; other sizes are interpolated.
    static constexpr float scale[][2] = {{0, 0}, {11, 14}, {12, 16}, {13, 18}, {15, 20}, {20, 26}, {28, 34}};
    constexpr int n = sizeof(scale) / sizeof(scale[0]);
    float k = theme().textScale, s = size / k, h = s * scale[n - 1][1] / scale[n - 1][0];
    for (int i = 1; i < n; i++)
        if (s <= scale[i][0]) {
            const float *a = scale[i - 1], *b = scale[i];
            h = a[1] + (s - a[0]) / (b[0] - a[0]) * (b[1] - a[1]);
            break;
        }
    return ceilToPixel(h * k);
}
float Font::ascent() const
{
    gfx_font* f = face();
    if (!f) return size;
    gfx_font_metrics m = gfx_font_measure(f, size);
    return (lineHeight() - m.ascent - m.descent) / 2 + m.ascent;
}
float Font::width(std::string_view text) const
{
    gfx_font* f = face();
    return f ? gfx_text_width(f, size, text.data(), static_cast<int>(text.size())) : 0;
}

// --- Theme --------------------------------------------------------------------------
namespace {

ThemeSettings settings;
Theme* current;
base::Prefs* prefs;

const tokens::Accent& findAccent(const std::string& name)
{
    for (const tokens::Accent& a : tokens::accents)
        if (name == a.name) return a;
    return tokens::accents[0];
}

constexpr int dayStart = 7, nightStart = 19;            // for mode = auto
bool isNight(int* msLeft)
{
    time_t now = time(nullptr);
    struct tm t;
    if (!localtime_r(&now, &t)) {
        *msLeft = -1;
        return false;
    }
    int minute = t.tm_hour * 60 + t.tm_min;
    bool night = minute < dayStart * 60 || minute >= nightStart * 60;
    int next = minute < dayStart * 60 ? dayStart * 60
             : minute < nightStart * 60 ? nightStart * 60 : (24 + dayStart) * 60;
    *msLeft = ((next - minute) * 60 - t.tm_sec + 1) * 1000;
    return night;
}

void build(const ThemeSettings& s, bool dark, Theme& t)
{
    using namespace tokens;
    auto role = [dark](RoleIndex i) { return dark ? roles[i].dark : roles[i].light; };
    const Accent& accent = findAccent(s.accent);
    const AccentTone& tone = dark ? accent.dark : accent.light;

    t.dark = dark;
    t.highContrast = s.highContrast;
    t.reduceMotion = s.reduceMotion;
    t.reduceTransparency = s.reduceTransparency;
    t.textScale = s.textScale;

    t.window = role(kWindow);
    t.content = role(kContent);
    t.sidebar = role(kSidebar);
    t.toolbar = role(kToolbar);
    t.toolbarInactive = role(kToolbarInactive);
    t.card = role(kCard);
    t.menu = role(kMenu);
    t.tooltip = role(kTooltip);
    t.onTooltip = role(kOnTooltip);
    t.segment = role(kSegment);
    t.text = role(kText);
    t.windowRadius = 17;
    t.menuRadius = 14;
    t.radius = 9;
    if (!dark) {
        t.window = 0xfff8f9fb;
        t.sidebar = 0xffe9eef7;
        t.toolbar = 0xfff5f8ff;
        t.toolbarInactive = 0xfff4f6fb;
    }
    t.textSecondary = role(kTextSecondary);
    t.textTertiary = role(kTextTertiary);
    t.textDisabled = role(kTextDisabled);
    t.control = role(kControl);
    t.controlHover = role(kControlHover);
    t.controlPressed = role(kControlPressed);
    t.controlDisabled = role(kControlDisabled);
    t.controlBorder = role(kControlBorder);
    t.field = role(kField);
    t.fieldBorder = role(kFieldBorder);
    t.track = role(kTrack);
    t.hover = t.rowHover = role(kHover);
    t.pressed = role(kPressed);
    t.rowAlternate = role(kContentAlt);
    t.separator = role(kSeparator);
    t.separatorStrong = t.border = role(kSeparatorStrong);
    t.selectionInactive = role(kSelectionInactive);
    t.danger = role(kDanger);
    t.dangerFill = role(kDangerFill);
    t.dangerFillHover = gfx_mix(t.dangerFill, 0xffffffff, 0.08f);
    t.dangerFillPressed = gfx_mix(t.dangerFill, 0xff000000, 0.12f);
    t.warning = role(kWarning);
    t.success = role(kSuccess);
    t.lumen = role(kLumen);
    t.onLumen = role(kOnLumen);

    t.accent = tone.fill;
    t.accentHover = tone.hover;
    t.accentPressed = tone.pressed;
    t.accentText = t.link = t.info = tone.text;
    t.onAccent = role(kOnAccent);
    t.selection = tone.fill;
    t.selectionText = t.onAccent;
    t.textSelection = gfx_with_alpha(tone.fill, dark ? 0.45f : 0.25f);
    t.focusRing = tone.text;
    t.shadow = dark ? 0x76000000 : 0x3818120a;

    if (s.highContrast) {
        t.text = dark ? 0xffffffff : 0xff000000;
        t.textSecondary = dark ? 0xffe6e3dd : 0xff2e2a24;
        t.textTertiary = dark ? 0xffd2cec6 : 0xff423d36;
        t.textDisabled = dark ? 0xff8c877e : 0xff79736a;
        t.window = t.sidebar = t.toolbar = t.toolbarInactive = dark ? 0xff000000 : 0xffffffff;
        t.content = t.card = t.menu = t.field = t.control = t.window;
        t.segment = t.control;
        t.rowAlternate = dark ? 0xff141312 : 0xfff2f0ec;
        t.controlHover = dark ? 0xff2c2a28 : 0xffeae8e3;
        t.controlPressed = dark ? 0xff43403c : 0xffdcd9d3;
        t.controlBorder = t.fieldBorder = t.border = t.separatorStrong = t.text;
        t.separator = gfx_with_alpha(t.text, 0.6f);
                t.tooltip = 0xff000000;
        t.reduceTransparency = true;
    }

    float k = s.textScale;
    auto font = [k](float size, Weight w) { Font f; f.size = size * k; f.weight = w; return f; };
    t.body = font(13, Weight::Regular);
    t.bodyStrong = font(13, Weight::SemiBold);
    t.caption = font(11, Weight::Regular);
    t.headline = font(15, Weight::SemiBold);
    t.title = font(20, Weight::SemiBold);
    t.largeTitle = font(28, Weight::SemiBold);
    t.mono = font(13, Weight::Regular);
    t.mono.mono = true;
    // Controls grow with their text, but not smaller than a finger or pointer needs.
    float grow = std::max(1.0f, k);
    t.controlHeight = __builtin_floorf(28 * grow + 0.5f);
    t.smallControlHeight = __builtin_floorf(22 * grow + 0.5f);
    t.rowHeight = __builtin_floorf(28 * grow + 0.5f);
    t.titleBarHeight = __builtin_floorf(38 * (1 + (grow - 1) / 2) + 0.5f);
    t.toolbarHeight = __builtin_floorf(48 * (1 + (grow - 1) / 2) + 0.5f);
    t.menuBarHeight = __builtin_floorf(28 * (1 + (grow - 1) / 2) + 0.5f);
}

ThemeSettings readSettings(const base::Prefs& p)
{
    ThemeSettings s;
    s.mode = p.get("mode", "light");
    s.accent = p.get("accent", tokens::accents[0].name);
    s.reduceTransparency = p.getBool("reduce_transparency", false) || p.get("effects") == "performance";
    s.reduceMotion = p.getBool("reduce_motion", false);
    s.highContrast = p.getBool("high_contrast", false);
    s.textScale = static_cast<float>(std::clamp(p.getDouble("text_scale", 1), 0.85, 1.5));
    return s;
}

}  // namespace

void applyTheme(const ThemeSettings& s)
{
    settings = s;
    int unused;
    if (!current) current = new Theme;
    build(settings, s.mode == "dark" || (s.mode == "auto" && isNight(&unused)), *current);
}

bool reloadTheme()
{
    if (!prefs) prefs = new base::Prefs("appearance");
    else prefs->reload();
    ThemeSettings s = readSettings(*prefs);
    int unused;
    bool dark = s.mode == "dark" || (s.mode == "auto" && isNight(&unused));
    bool same = current && s.accent == settings.accent && dark == current->dark &&
                s.reduceTransparency == settings.reduceTransparency && s.mode == settings.mode &&
                s.reduceMotion == settings.reduceMotion && s.highContrast == settings.highContrast &&
                s.textScale == settings.textScale;
    if (!same) applyTheme(s);
    return !same;
}
bool sidebarMaterial() { return prefs && prefs->get("effects") == "high"; }
int themeWatchFd() { return prefs ? prefs->watchFd() : -1; }
int msUntilThemeChange()
{
    int left = -1;
    if (settings.mode == "auto") isNight(&left);
    return left;
}

const Theme& theme()
{
    if (!current) reloadTheme();
    return *current;
}

Color accentColor(const std::string& name, bool dark)
{
    const tokens::Accent& a = findAccent(name);
    return dark ? a.dark.fill : a.light.fill;
}
std::vector<std::string> accentNames()
{
    std::vector<std::string> names;
    for (const tokens::Accent& a : tokens::accents) names.push_back(a.name);
    return names;
}

}  // namespace mk
