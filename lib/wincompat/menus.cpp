#include "engine.h"

namespace wincompat
{
namespace
{
constexpr unsigned first = Menu::first;

Menu* lookup(Window& window, Word handle)
{
    if (handle < first || handle - first >= window.menus.size()) return nullptr;
    auto& menu = window.menus[size_t(handle - first)];
    return menu.exists ? &menu : nullptr;
}

Command* byId(Window& window, Menu& menu, unsigned key, unsigned& budget)
{
    if (!budget) return nullptr;
    --budget;
    for (auto& e : menu.entries) {
        if (auto* child = lookup(window, e.submenu)) {
            if (auto* match = byId(window, *child, key, budget)) return match;
        } else if (e.id == key && !e.separator) return &e;
    }
    return nullptr;
}

bool contains(Window& window, Menu& menu, unsigned handle, unsigned& budget)
{
    if (!budget) return true;
    --budget;
    for (auto& e : menu.entries) {
        if (e.submenu == handle) return true;
        if (auto* sub = lookup(window, e.submenu))
            if (contains(window, *sub, handle, budget)) return true;
    }
    return false;
}

void destroy(Window& window, Menu& menu, unsigned& items)
{
    if (!menu.exists) return;
    menu.exists = false;
    for (auto& entry : menu.entries) if (auto* sub = lookup(window, entry.submenu)) destroy(window, *sub, items);
    items -= unsigned(menu.entries.size());
    menu.entries.clear();
}
}

void Runtime::command(unsigned handle, unsigned index)
{
    auto* found = lookup(p->window, handle);
    if (!found || index >= found->entries.size() || !p->window.visible) return;
    auto& item = found->entries[index];
    if (item.enabled && !item.separator && !item.submenu)
        p->post({Process::Main, 0x111, item.id & 65535});
}

bool Process::menuCall(string_view fn, bool wide, Word& result, unsigned& count)
{
    if (fn.find("Menu") == string_view::npos && fn != "GetSubMenu") return false;
    auto call = [&](unsigned n, Word v, bool dirty = false) {
        if (dirty) { ++window.menuRevision; changed(); }
        count = n;
        result = v;
        return true;
    };
    if (fn == "CreateMenu" || fn == "CreatePopupMenu") {
        size_t i = 0;
        while (i < window.menus.size() && window.menus[i].exists) ++i;
        if (i == 96) return call(0, 0);
        if (i == window.menus.size()) window.menus.emplace_back();
        window.menus[i].exists = true;
        return call(0, first + i);
    }
    Word a = arg(0);
    auto* menu = lookup(window, a);
    if (fn == "IsMenu") return call(1, menu != nullptr);
    if (fn == "GetMenu") return call(1, a == Main ? window.menu : 0);
    if (fn == "SetMenu") {
        if (a != Main || (arg(1) && !lookup(window, arg(1)))) return call(2, 0);
        window.menu = unsigned(arg(1));
        return call(2, 1, true);
    }
    if (fn == "DrawMenuBar") return call(1, a == Main, a == Main);
    if (fn == "DestroyMenu") {
        if (!menu) return call(1, 0);
        if (a == window.menu) window.menu = 0;
        destroy(window, *menu, menuItems);
        return call(1, 1, true);
    }
    if (fn == "GetMenuItemCount") return call(1, menu ? menu->entries.size() : 0xffffffffu);
    if (fn == "AppendMenu" || fn == "InsertMenu") {
        unsigned offset = fn == "AppendMenu" ? 1 : 2;
        unsigned flags = unsigned(arg(offset)), id = unsigned(arg(offset + 1));
        if (!menu || menuItems >= 1024 || (flags & (4 | 0x100))) return call(offset + 3, 0);
        Command entry;
        entry.id = id;
        entry.separator = flags & 0x800;
        entry.enabled = !(flags & 3);
        entry.checked = flags & 8;
        if (!entry.separator && arg(offset + 2)) entry.text = text(arg(offset + 2), wide, 512);
        if (flags & 16) {
            auto* child = lookup(window, id);
            unsigned budget = 24;
            if (!child || a == id || contains(window, *child, unsigned(a), budget)) return call(offset + 3, 0);
            for (auto& other : window.menus) for (auto& e : other.entries)
                if (e.submenu == id) return call(offset + 3, 0);
            entry.submenu = id;
        }
        size_t i = menu->entries.size();
        if (offset == 2) {
            if (flags & 0x400) i = std::min(size_t(unsigned(arg(1))), i);
            else for (size_t j = 0; j < i; ++j) if (menu->entries[j].id == unsigned(arg(1))) { i = j; break; }
        }
        menu->entries.insert(menu->entries.begin() + i, std::move(entry));
        ++menuItems;
        return call(offset + 3, 1, true);
    }
    if (fn == "GetMenuItemRect") {
        auto* bar = lookup(window, arg(1));
        if (!bar || arg(2) >= bar->entries.size() || !arg(3)) return call(4, 0);
        int x = 0, w = 0;
        for (unsigned i = 0; i <= unsigned(arg(2)); ++i) {
            x += w;
            w = int(bar->entries[i].text.size()) * 8 + 18;
        }
        Word dest = arg(3);
        write(dest, 4, x);
        write(dest + 4, 4, -30);
        write(dest + 8, 4, x + w);
        write(dest + 12, 4, 0);
        return call(4, 1);
    }
    if (fn == "GetSubMenu" || fn == "GetMenuItemID") {
        bool sub = fn == "GetSubMenu";
        if (!menu || arg(1) >= menu->entries.size()) return call(2, sub ? 0 : 0xffffffffu);
        auto& e = menu->entries[size_t(arg(1))];
        return call(2, sub ? e.submenu : e.submenu ? 0xffffffffu : e.id);
    }
    if (fn == "CheckMenuItem" || fn == "EnableMenuItem" || fn == "GetMenuState") {
        unsigned flags = unsigned(arg(2)), id = unsigned(arg(1)), budget = 96;
        if (!menu) return call(3, 0xffffffffu);
        Command* item = (flags & 0x400) ? (id < menu->entries.size() ? &menu->entries[id] : nullptr) :
                        byId(window, *menu, id, budget);
        if (!item) return call(3, 0xffffffffu);
        unsigned was = (item->checked ? 8 : 0) | (item->enabled ? 0 : 3);
        if (fn == "GetMenuState") return call(3, was | (item->submenu ? 16 : 0) | (item->separator ? 0x800 : 0));
        if (fn == "CheckMenuItem") { item->checked = flags & 8; return call(3, was & 8, true); }
        item->enabled = !(flags & 3);
        return call(3, was & 3, true);
    }
    return false;
}
}
