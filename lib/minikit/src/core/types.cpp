#include <minikit/types.h>

#include <base/files.h>
#include <base/strings.h>

#include <cstring>

#include "host.h"

namespace mk {

// --- Shortcuts -----------------------------------------------------------------
namespace {

struct KeyName {
    const char* name;
    int code;
};
// The first name of a code is the one that is displayed.
constexpr KeyName keyNames[] = {
    {"Esc", KEY_ESC}, {"Escape", KEY_ESC}, {"Enter", KEY_ENTER}, {"Return", KEY_ENTER},
    {"Tab", KEY_TAB}, {"Space", KEY_SPACE}, {"Backspace", KEY_BACKSPACE},
    {"Delete", KEY_DELETE}, {"Del", KEY_DELETE}, {"Insert", KEY_INSERT}, {"Ins", KEY_INSERT},
    {"Left", KEY_LEFT}, {"Right", KEY_RIGHT}, {"Up", KEY_UP}, {"Down", KEY_DOWN},
    {"Home", KEY_HOME}, {"End", KEY_END}, {"Page Up", KEY_PAGEUP}, {"PageUp", KEY_PAGEUP},
    {"PgUp", KEY_PAGEUP}, {"Page Down", KEY_PAGEDOWN}, {"PageDown", KEY_PAGEDOWN},
    {"PgDn", KEY_PAGEDOWN}, {"F1", KEY_F1}, {"F2", KEY_F2}, {"F3", KEY_F3}, {"F4", KEY_F4},
    {"F5", KEY_F5}, {"F6", KEY_F6}, {"F7", KEY_F7}, {"F8", KEY_F8}, {"F9", KEY_F9},
    {"F10", KEY_F10}, {"F11", KEY_F11}, {"F12", KEY_F12}, {"Print", KEY_SYSRQ},
    {"Pause", KEY_PAUSE}, {"Menu", KEY_MENU}, {"Mute", KEY_MUTE},
    {"Volume Up", KEY_VOLUMEUP}, {"Volume Down", KEY_VOLUMEDOWN},
};

char baseOfShifted(char c)
{
    switch (c) {
    case '!': return '1'; case '@': return '2'; case '#': return '3'; case '$': return '4';
    case '%': return '5'; case '^': return '6'; case '&': return '7'; case '*': return '8';
    case '(': return '9'; case ')': return '0'; case '_': return '-'; case '{': return '[';
    case '}': return ']'; case '|': return '\\'; case ':': return ';'; case '"': return '\'';
    case '<': return ','; case '>': return '.'; case '?': return '/'; case '~': return '`';
    }
    return 0;
}

}  // namespace

Shortcut::Shortcut(const char* text)
{
    std::string_view rest = text ? text : "";
    while (!rest.empty()) {
        size_t plus = rest.find('+', 1);        // from 1: "Ctrl++" ends with a plus key
        std::string_view part = rest.substr(0, plus);
        if (plus != std::string_view::npos) {
            if (part == "Ctrl") mods.ctrl = true;
            else if (part == "Shift") mods.shift = true;
            else if (part == "Alt") mods.alt = true;
            else if (part == "Super" || part == "Cmd") mods.super = true;
            rest = rest.substr(plus + 1);
            continue;
        }
        for (const KeyName& k : keyNames)
            if (part == k.name) {
                code = k.code;
                return;
            }
        std::string low = base::lower(part);
        int offset = 0;
        base = gfx_utf8_next(low.data(), static_cast<int>(low.size()), &offset);
        if (base < 128 && base != 0)
            if (char plain = baseOfShifted(static_cast<char>(base))) {
                base = static_cast<uint32_t>(plain);
                mods.shift = true;
            }
        return;
    }
}

bool Shortcut::matches(const KeyEvent& e) const
{
    if (mods.ctrl != e.mods.ctrl || mods.alt != e.mods.alt || mods.super != e.mods.super)
        return false;
    // "+" shares its key with "=" on most layouts; zooming in works with both.
    if (base == '+') return e.base == '=' || e.base == '+' || e.code == KEY_KPPLUS;
    if (base == '-' && e.code == KEY_KPMINUS) return mods.shift == e.mods.shift;
    if (mods.shift != e.mods.shift) return false;
    if (code) return e.code == code || (code == KEY_ENTER && e.code == KEY_KPENTER);
    return base != 0 && e.base == base;
}

std::string Shortcut::display() const
{
    if (!*this) return "";
    std::string key;
    bool shift = mods.shift;
    if (code) {
        for (const KeyName& k : keyNames)
            if (k.code == code) {
                key = k.name;
                break;
            }
    } else {
        char utf8[4];
        key.assign(utf8, static_cast<size_t>(gfx_utf8_encode(base, utf8)));
        if (key.size() == 1 && key[0] >= 'a' && key[0] <= 'z')
            key[0] = static_cast<char>(key[0] - 'a' + 'A');
        if (shift && base == '/') key = "?", shift = false;     // read as one character
    }
    std::string out;
    if (mods.ctrl) out += "Ctrl+";
    if (mods.alt) out += "Alt+";
    if (shift) out += "Shift+";
    if (mods.super) out += "Super+";
    return out + key;
}

// --- Data bundles -----------------------------------------------------------------
bool DataBundle::has(const char* mime) const { return get(mime) != nullptr; }

const std::string* DataBundle::get(const char* mime) const
{
    for (const auto& item : items)
        if (item.first == mime) return &item.second;
    return nullptr;
}

void DataBundle::set(const char* mime, std::string data)
{
    for (auto& item : items)
        if (item.first == mime) {
            item.second = std::move(data);
            return;
        }
    items.emplace_back(mime, std::move(data));
}

DataBundle DataBundle::text(std::string s)
{
    DataBundle b;
    b.set("text/plain", std::move(s));
    return b;
}

DataBundle DataBundle::files(const std::vector<std::string>& paths)
{
    std::string uris;
    for (const std::string& p : paths) uris += "file://" + base::percentEncode(p, "/") + "\r\n";
    DataBundle b;
    b.set("text/uri-list", std::move(uris));
    b.set("text/plain", base::join(paths, "\n"));
    return b;
}

std::vector<std::string> DataBundle::filePaths() const
{
    std::vector<std::string> paths;
    const std::string* list = get("text/uri-list");
    if (!list) return paths;
    for (const std::string& raw : base::split(*list, '\n', false)) {
        std::string line = base::trim(raw);
        if (line.empty() || line[0] == '#' || !base::startsWith(line, "file://")) continue;
        std::string rest = line.substr(7);
        if (size_t slash = rest.find('/'); slash != std::string::npos && slash > 0) {
            if (rest.substr(0, slash) != "localhost") continue;
            rest = rest.substr(slash);
        }
        std::string path = base::percentDecode(rest);
        // A path is a C string for every system call: refuse embedded zeros.
        if (!path.empty() && path[0] == '/' && path.find('\0') == std::string::npos)
            paths.push_back(std::move(path));
    }
    return paths;
}

int keyCodeOf(uint32_t base)
{
    static const struct { const char* keys; int first; } rows[] = {
        {"1234567890-=", KEY_1}, {"qwertyuiop[]", KEY_Q}, {"asdfghjkl;'`", KEY_A}, {"\\zxcvbnm,./", KEY_BACKSLASH}};
    if (base == ' ') return KEY_SPACE;
    if (base > 32 && base < 127)
        for (const auto& row : rows)
            if (const char* at = strchr(row.keys, static_cast<int>(base))) return row.first + static_cast<int>(at - row.keys);
    return 0;
}

}  // namespace mk
