// Keyboard layouts: key code -> character.  US and the standard Ukrainian
// layout (apostrophe on the grave key, hryvnia sign with Shift, ґ with AltGr+г
// and on the extra ISO key).
#include <minios/input.h>

#include "server.h"

namespace ws {

namespace {
struct Entry {
    uint8_t code;
    uint32_t plain, shift;
};

const Entry kUS[] = {
    {KEY_GRAVE, '`', '~'}, {KEY_1, '1', '!'}, {KEY_2, '2', '@'}, {KEY_3, '3', '#'},
    {KEY_4, '4', '$'}, {KEY_5, '5', '%'}, {KEY_6, '6', '^'}, {KEY_7, '7', '&'},
    {KEY_8, '8', '*'}, {KEY_9, '9', '('}, {KEY_0, '0', ')'}, {KEY_MINUS, '-', '_'},
    {KEY_EQUAL, '=', '+'},
    {KEY_Q, 'q', 'Q'}, {KEY_W, 'w', 'W'}, {KEY_E, 'e', 'E'}, {KEY_R, 'r', 'R'},
    {KEY_T, 't', 'T'}, {KEY_Y, 'y', 'Y'}, {KEY_U, 'u', 'U'}, {KEY_I, 'i', 'I'},
    {KEY_O, 'o', 'O'}, {KEY_P, 'p', 'P'}, {KEY_LEFTBRACE, '[', '{'}, {KEY_RIGHTBRACE, ']', '}'},
    {KEY_BACKSLASH, '\\', '|'},
    {KEY_A, 'a', 'A'}, {KEY_S, 's', 'S'}, {KEY_D, 'd', 'D'}, {KEY_F, 'f', 'F'},
    {KEY_G, 'g', 'G'}, {KEY_H, 'h', 'H'}, {KEY_J, 'j', 'J'}, {KEY_K, 'k', 'K'},
    {KEY_L, 'l', 'L'}, {KEY_SEMICOLON, ';', ':'}, {KEY_APOSTROPHE, '\'', '"'},
    {KEY_Z, 'z', 'Z'}, {KEY_X, 'x', 'X'}, {KEY_C, 'c', 'C'}, {KEY_V, 'v', 'V'},
    {KEY_B, 'b', 'B'}, {KEY_N, 'n', 'N'}, {KEY_M, 'm', 'M'}, {KEY_COMMA, ',', '<'},
    {KEY_DOT, '.', '>'}, {KEY_SLASH, '/', '?'}, {KEY_SPACE, ' ', ' '}, {KEY_102ND, '<', '>'},
    {KEY_KP0, '0', '0'}, {KEY_KP1, '1', '1'}, {KEY_KP2, '2', '2'}, {KEY_KP3, '3', '3'},
    {KEY_KP4, '4', '4'}, {KEY_KP5, '5', '5'}, {KEY_KP6, '6', '6'}, {KEY_KP7, '7', '7'},
    {KEY_KP8, '8', '8'}, {KEY_KP9, '9', '9'}, {KEY_KPDOT, '.', '.'}, {KEY_KPPLUS, '+', '+'},
    {KEY_KPMINUS, '-', '-'}, {KEY_KPASTERISK, '*', '*'}, {KEY_KPSLASH, '/', '/'},
};

const Entry kUA[] = {
    {KEY_GRAVE, '\'', 0x20b4}, {KEY_1, '1', '!'}, {KEY_2, '2', '"'}, {KEY_3, '3', 0x2116},
    {KEY_4, '4', ';'}, {KEY_5, '5', '%'}, {KEY_6, '6', ':'}, {KEY_7, '7', '?'},
    {KEY_8, '8', '*'}, {KEY_9, '9', '('}, {KEY_0, '0', ')'}, {KEY_MINUS, '-', '_'},
    {KEY_EQUAL, '=', '+'},
    {KEY_Q, 0x439, 0x419}, {KEY_W, 0x446, 0x426}, {KEY_E, 0x443, 0x423}, {KEY_R, 0x43a, 0x41a},
    {KEY_T, 0x435, 0x415}, {KEY_Y, 0x43d, 0x41d}, {KEY_U, 0x433, 0x413}, {KEY_I, 0x448, 0x428},
    {KEY_O, 0x449, 0x429}, {KEY_P, 0x437, 0x417}, {KEY_LEFTBRACE, 0x445, 0x425},
    {KEY_RIGHTBRACE, 0x457, 0x407}, {KEY_BACKSLASH, '\\', '/'},
    {KEY_A, 0x444, 0x424}, {KEY_S, 0x456, 0x406}, {KEY_D, 0x432, 0x412}, {KEY_F, 0x430, 0x410},
    {KEY_G, 0x43f, 0x41f}, {KEY_H, 0x440, 0x420}, {KEY_J, 0x43e, 0x41e}, {KEY_K, 0x43b, 0x41b},
    {KEY_L, 0x434, 0x414}, {KEY_SEMICOLON, 0x436, 0x416}, {KEY_APOSTROPHE, 0x454, 0x404},
    {KEY_Z, 0x44f, 0x42f}, {KEY_X, 0x447, 0x427}, {KEY_C, 0x441, 0x421}, {KEY_V, 0x43c, 0x41c},
    {KEY_B, 0x438, 0x418}, {KEY_N, 0x442, 0x422}, {KEY_M, 0x44c, 0x42c}, {KEY_COMMA, 0x431, 0x411},
    {KEY_DOT, 0x44e, 0x42e}, {KEY_SLASH, '.', ','}, {KEY_102ND, 0x491, 0x490},
};
// Third level (AltGr).
const Entry kUAAlt[] = {{KEY_U, 0x491, 0x490}, {KEY_GRAVE, '`', '~'}, {KEY_3, '#', '#'},
                        {KEY_4, '$', '$'}, {KEY_APOSTROPHE, '\'', '"'}};
const Entry kUSAlt[] = {{KEY_E, 0x20ac, 0x20ac}};      // euro sign

struct Layout {
    const char* id;
    const Entry* keys;
    size_t count;
    const Entry* alt;
    size_t altCount;
};
const Layout kLayouts[] = {
    {"us", kUS, sizeof(kUS) / sizeof(Entry), kUSAlt, sizeof(kUSAlt) / sizeof(Entry)},
    {"ua", kUA, sizeof(kUA) / sizeof(Entry), kUAAlt, sizeof(kUAAlt) / sizeof(Entry)},
};
constexpr int kLayoutCount = sizeof(kLayouts) / sizeof(kLayouts[0]);

const Entry* find(const Entry* table, size_t count, uint32_t code)
{
    for (size_t i = 0; i < count; i++)
        if (table[i].code == code) return &table[i];
    return nullptr;
}

bool isKeypad(uint32_t code)
{
    return (code >= KEY_KP7 && code <= KEY_KPDOT) || code == KEY_KPASTERISK || code == KEY_KPSLASH;
}

bool isLowerLetter(uint32_t cp)
{
    return (cp >= 'a' && cp <= 'z') || (cp >= 0x430 && cp <= 0x45f) || cp == 0x491;
}

int encodeUtf8(uint32_t cp, char* out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xc0 | cp >> 6);
        out[1] = (char)(0x80 | (cp & 0x3f));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xe0 | cp >> 12);
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
        out[2] = (char)(0x80 | (cp & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | cp >> 18);
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
    out[3] = (char)(0x80 | (cp & 0x3f));
    return 4;
}

struct Name {
    const char* name;
    int code;
};
const Name kNames[] = {
    {"esc", KEY_ESC}, {"escape", KEY_ESC}, {"enter", KEY_ENTER}, {"return", KEY_ENTER},
    {"tab", KEY_TAB}, {"space", KEY_SPACE}, {"backspace", KEY_BACKSPACE}, {"delete", KEY_DELETE},
    {"insert", KEY_INSERT}, {"left", KEY_LEFT}, {"right", KEY_RIGHT}, {"up", KEY_UP},
    {"down", KEY_DOWN}, {"home", KEY_HOME}, {"end", KEY_END}, {"pageup", KEY_PAGEUP},
    {"pagedown", KEY_PAGEDOWN}, {"shift", KEY_LEFTSHIFT}, {"leftshift", KEY_LEFTSHIFT},
    {"rightshift", KEY_RIGHTSHIFT}, {"ctrl", KEY_LEFTCTRL}, {"leftctrl", KEY_LEFTCTRL},
    {"rightctrl", KEY_RIGHTCTRL}, {"alt", KEY_LEFTALT}, {"leftalt", KEY_LEFTALT},
    {"altgr", KEY_RIGHTALT}, {"rightalt", KEY_RIGHTALT}, {"super", KEY_LEFTMETA},
    {"meta", KEY_LEFTMETA}, {"leftmeta", KEY_LEFTMETA}, {"rightmeta", KEY_RIGHTMETA},
    {"capslock", KEY_CAPSLOCK}, {"menu", KEY_MENU}, {"minus", KEY_MINUS}, {"equal", KEY_EQUAL},
    {"comma", KEY_COMMA}, {"dot", KEY_DOT}, {"slash", KEY_SLASH}, {"semicolon", KEY_SEMICOLON},
    {"apostrophe", KEY_APOSTROPHE}, {"grave", KEY_GRAVE}, {"backslash", KEY_BACKSLASH},
    {"leftbrace", KEY_LEFTBRACE}, {"rightbrace", KEY_RIGHTBRACE}, {"102nd", KEY_102ND},
    {"sysrq", KEY_SYSRQ}, {"print", KEY_SYSRQ}, {"pause", KEY_PAUSE}, {"mute", KEY_MUTE},
    {"volumeup", KEY_VOLUMEUP}, {"volumedown", KEY_VOLUMEDOWN}, {"power", KEY_POWER},
    {"kpenter", KEY_KPENTER}, {"numlock", KEY_NUMLOCK}, {"scrolllock", KEY_SCROLLLOCK},
    {"f1", KEY_F1}, {"f2", KEY_F2}, {"f3", KEY_F3}, {"f4", KEY_F4}, {"f5", KEY_F5},
    {"f6", KEY_F6}, {"f7", KEY_F7}, {"f8", KEY_F8}, {"f9", KEY_F9}, {"f10", KEY_F10},
    {"f11", KEY_F11}, {"f12", KEY_F12},
};
}  // namespace

int layoutCount() { return kLayoutCount; }
const char* layoutId(int index) { return index >= 0 && index < kLayoutCount ? kLayouts[index].id : ""; }

int layoutByName(const std::string& id)
{
    for (int i = 0; i < kLayoutCount; i++)
        if (id == kLayouts[i].id) return i;
    if (id == "uk") return 1;           // the language code is a common mistake
    if (id == "en") return 0;
    return -1;
}

KeyMapping translateKey(int layout, uint32_t code, uint32_t mods, bool caps)
{
    KeyMapping out;
    if (layout < 0 || layout >= kLayoutCount) layout = 0;
    const Layout& l = kLayouts[layout];
    const Entry* us = find(kUS, sizeof(kUS) / sizeof(Entry), code);
    out.base = us ? us->plain : 0;
    const Entry* e = nullptr;
    if (mods & LUMA_MOD_ALTGR) e = find(l.alt, l.altCount, code);
    if (!e) e = find(l.keys, l.count, code);
    if (!e) e = us;
    if (!e) {
        // Not a printing key.  The keypad's Enter is Enter.
        out.sym = LUMA_SYM_KEY | (code == KEY_KPENTER ? KEY_ENTER : code);
        return out;
    }
    bool shift = mods & LUMA_MOD_SHIFT;
    if (caps && isLowerLetter(e->plain)) shift = !shift;
    out.sym = shift ? e->shift : e->plain;
    // Shortcuts do not type.
    if (!(mods & (LUMA_MOD_CTRL | LUMA_MOD_ALT | LUMA_MOD_SUPER))) encodeUtf8(out.sym, out.text);
    return out;
}

int keyCodeByName(const std::string& name)
{
    if (name.size() == 1) {
        uint32_t c = (unsigned char)name[0];
        if (c >= 'A' && c <= 'Z') c += 32;
        for (const Entry& e : kUS)
            if (e.plain == c && !isKeypad(e.code)) return e.code;
    }
    for (const Name& n : kNames)
        if (name == n.name) return n.code;
    if (name.size() > 1 && name[0] == '#') {
        int v = 0;
        for (size_t i = 1; i < name.size(); i++) {
            if (name[i] < '0' || name[i] > '9') return -1;
            v = v * 10 + (name[i] - '0');
            if (v > KEY_CODE_MAX) return -1;
        }
        return v;
    }
    return -1;
}

bool keyForChar(int layout, uint32_t cp, uint32_t* code, bool* shift, bool* altgr)
{
    if (layout < 0 || layout >= kLayoutCount) layout = 0;
    const Layout& l = kLayouts[layout];
    *altgr = false;
    auto search = [&](const Entry* table, size_t count) {
        for (size_t i = 0; i < count; i++) {
            if (isKeypad(table[i].code)) continue;
            if (table[i].plain == cp || table[i].shift == cp) {
                *code = table[i].code;
                *shift = table[i].plain != cp;
                return true;
            }
        }
        return false;
    };
    if (search(l.keys, l.count)) return true;
    if (search(l.alt, l.altCount)) {
        *altgr = true;
        return true;
    }
    // Keys the layout leaves alone (space) come from the US table, unless the
    // layout puts something else on that key.
    for (const Entry& e : kUS) {
        if ((e.plain != cp && e.shift != cp) || isKeypad(e.code)) continue;
        if (find(l.keys, l.count, e.code)) continue;
        *code = e.code;
        *shift = e.plain != cp;
        return true;
    }
    return false;
}

}  // namespace ws
