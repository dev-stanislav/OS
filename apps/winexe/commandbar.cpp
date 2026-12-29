#include "commandbar.h"

namespace winexe
{
namespace
{
string caption(const string& s)
{
    string result;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            if (i + 1 == s.size() || s[i + 1] != '&') continue;
            ++i;
        }
        if (s[i] == '\t') result += "   ";
        else result += s[i];
    }
    return result;
}
}

const wincompat::Menu* CommandBar::lookup(unsigned id) const
{
    auto index = id - wincompat::Menu::first;
    const auto& list = run.window().menus;
    if (index >= list.size() || !list[index].exists) return nullptr;
    return &list[index];
}

Rect CommandBar::itemRect(unsigned item) const
{
    auto* menu = lookup(run.window().menu);
    if (!menu || item >= menu->entries.size()) return {};
    Rect r{6, 3, 0, 25};
    for (unsigned i = 0; i <= item; ++i) {
        r.x += r.w;
        r.w = std::min(220.f, 20 + textSize(caption(menu->entries[i].text), {14}).w);
    }
    return r;
}

int CommandBar::indexAt(Point pos) const
{
    auto* bar = lookup(run.window().menu);
    if (!bar) return -1;
    for (unsigned i = 0; i < bar->entries.size(); ++i) {
        auto rect = itemRect(i);
        if (rect.x >= bounds().w) break;
        if (rect.contains(pos) && bar->entries[i].enabled) return int(i);
    }
    return -1;
}

vector<MenuItem> CommandBar::items(unsigned handle, unsigned depth)
{
    auto* menu = lookup(handle);
    vector<MenuItem> result;
    if (!menu || depth > 16) return result;
    for (unsigned i = 0; i < menu->entries.size(); ++i) {
        auto& e = menu->entries[i];
        if (e.separator) { result.push_back(MenuItem::line()); continue; }
        MenuItem item;
        item.title = caption(e.text);
        item.enabled = e.enabled;
        item.checked = e.checked;
        if (e.submenu) item.submenu = items(e.submenu, depth + 1);
        else item.action = [this, handle, i] { run.command(handle, i); resume(); };
        result.push_back(std::move(item));
    }
    return result;
}

bool CommandBar::mouseDown(const MouseEvent& e)
{
    int index = indexAt(e.pos);
    if (index < 0 || e.button != 1) return false;
    auto menu = run.window().menu;
    auto& entry = lookup(menu)->entries[index];
    if (entry.submenu) Menu(items(entry.submenu, 1)).popupBelow(this, itemRect(index));
    else { run.command(menu, index); resume(); }
    return true;
}

void CommandBar::mouseMove(const MouseEvent& e)
{
    int index = indexAt(e.pos);
    if (hot != index) { hot = index; invalidate(); }
}

void CommandBar::mouseLeave()
{
    hot = -1;
    invalidate();
}

void CommandBar::paint(Painter& p)
{
    auto* bar = lookup(run.window().menu);
    if (!bar) return;
    const auto& t = theme();
    p.hline(0, bounds().h - 1, bounds().w, t.separator);
    for (unsigned i = 0; i < bar->entries.size(); ++i) {
        auto r = itemRect(i);
        if (r.x >= bounds().w) break;
        if (hot == int(i)) p.fill(r, 6, t.hover);
        const auto& e = bar->entries[i];
        p.text(caption(e.text), r, {14}, e.enabled ? t.text : t.textSecondary, TextAlign::Center);
    }
}
}
