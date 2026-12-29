#include "engine.h"

namespace wincompat
{
bool Process::appendControl(Control item, Word atom, const string& cls)
{
    if (window.controls.size() >= MaxControls) return fail("Window control limit reached");
    if (cls == "button" || atom == 0x80) {
        unsigned kind = item.style & 15;
        item.kind = kind == 7 ? ControlKind::Group : (kind >= 2 && kind <= 6) || kind == 9 ?
                    ControlKind::Check : ControlKind::Button;
    } else if (cls == "static" || atom == 0x82) item.kind = ControlKind::Label;
    else if (cls == "edit" || atom == 0x81) item.kind = ControlKind::Edit;
    else if (cls == "msctls_progress32") item.kind = ControlKind::Progress;
    else if (cls == "msctls_statusbar32") {
        item.kind = ControlKind::Label;
        item.status = true;
        item.x = 0;
        item.w = window.width;
        item.h = 24;
        item.y = window.height - item.h;
    }
    else if (cls == "combobox" || atom == 0x85) item.kind = ControlKind::Combo;
    else return fail("Unsupported Windows control: " + (cls.empty() ? hex(atom) : cls));
    window.controls.push_back(std::move(item));
    return true;
}

// CB_* messages operate on the control itself. Only a user selection
// generates CBN_SELCHANGE. Programmatic selection never re-enters the app.
Word Process::comboMessage(Control& c, unsigned msg, Word w, Word l, bool wide)
{
    const Word error = trim(-Word(1));
    int n = int(c.options.size()), index = signed32(w);
    bool valid = index >= 0 && index < n;
    auto select = [&](int i) {
        c.selected = i;
        c.text = i < 0 ? string() : c.options[i];
        changed();
        return i < 0 ? error : Word(i);
    };
    switch (msg) {
    case 0x143: case 0x14a: { // CB_ADDSTRING, CB_INSERTSTRING
        if (n >= 256) return trim(-Word(2));
        string s = text(l, wide, 512);
        unsigned size = unsigned(s.size());
        for (auto& v : c.options) size += unsigned(v.size());
        if (size > MaxString) return trim(-Word(2));
        int at = n;
        if (msg == 0x143 && (c.style & 0x100)) {
            at = 0;
            string key = lower(s);
            while (at < n && lower(c.options[at]) <= key) ++at;
        } else if (msg == 0x14a && valid) at = index;
        c.options.insert(c.options.begin() + at, std::move(s));
        c.itemData.insert(c.itemData.begin() + at, 0);
        if (c.selected >= at) ++c.selected;
        changed();
        return at;
    }
    case 0x144: // CB_DELETESTRING
        if (!valid) return error;
        c.options.erase(c.options.begin() + index);
        c.itemData.erase(c.itemData.begin() + index);
        if (c.selected == index) select(-1);
        else if (c.selected > index) --c.selected;
        changed();
        return n - 1;
    case 0x146: return n;
    case 0x147: return c.selected < 0 ? error : Word(c.selected);
    case 0x148: return valid ? putText(l, c.options[index], wide, MaxString + 1) : error;
    case 0x149:
        if (!valid) return error;
        return wide ? encodeWide(c.options[index]).size() / 2 : c.options[index].size();
    case 0x14b: // CB_RESETCONTENT
        c.options.clear();
        c.itemData.clear();
        select(-1);
        return 0;
    case 0x14c: case 0x14d: case 0x158: {
        string key = lower(text(l, wide, 512));
        for (int i = 0; i < n; ++i) {
            int at = ((valid ? index + 1 : 0) + i) % n;
            string candidate = lower(c.options[at]);
            if (msg == 0x158 ? candidate == key : candidate.find(key) == 0)
                return msg == 0x14d ? select(at) : Word(at);
        }
        return error;
    }
    case 0x14e: return valid || index == -1 ? select(index) : error;
    case 0x150: return valid ? c.itemData[index] : error;
    case 0x151:
        if (!valid) return error;
        c.itemData[index] = l;
        return 0;
    default: return 0;
    }
}
}
