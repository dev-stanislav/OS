#include "engine.h"

namespace wincompat
{
bool Process::windowCall(const string& name, Word& result, unsigned& count)
{
    const bool wide = name.back() == 'W';
    string_view fn(name);
    if (wide || name.back() == 'A') fn.remove_suffix(1);
    auto call = [&](unsigned n, Word v) {
        count = n;
        result = v;
        return true;
    };
    auto byId = [&](Word id) -> Word {
        for (size_t i = 0; i < window.controls.size(); ++i)
            if (window.controls[i].id == uint32_t(id)) return First + i;
        return 0;
    };
    Word a = arg(0);
    Control* item = control(a);
    bool main = a == Main && window.exists;
    if (fn == "ShowWindow" || fn == "ShowWindowAsync") {
        if (!main && !item) return call(2, 0);
        auto& visible = item ? item->visible : window.visible;
        bool was = visible;
        visible = arg(1) != 0;
        if (main && visible && !was) {
            post({Main, 5, 0, Word(window.width) | (Word(window.height) << 16)});
            post({Main, 15});
        }
        changed();
        return call(2, was);
    }
    if (fn == "IsWindow") return call(1, main || item);
    if (fn == "IsWindowVisible") return call(1, window.visible && (main || (item && item->visible)));
    if (fn == "IsWindowEnabled") return call(1, main || (item && item->enabled));
    if (fn == "EnableWindow") {
        if (!item) return call(2, 0);
        bool was = item->enabled;
        item->enabled = bool(arg(1));
        changed();
        return call(2, !was);
    }
    if (fn == "GetParent") return call(1, item ? Main : 0);
    if (fn == "GetDlgItem") return call(2, byId(arg(1)));
    if (fn == "GetDlgCtrlID") return call(1, item ? item->id : 0);
    if (fn == "SetFocus") {
        Word was = focus;
        if (main || item) focus = a;
        return call(1, was);
    }
    if (fn == "GetFocus") return call(0, active ? focus : 0);
    if (fn == "GetActiveWindow" || fn == "GetForegroundWindow") return call(0, active && window.visible ? Main : 0);
    if (fn == "GetWindowLong" || fn == "SetWindowLong" || fn == "GetWindowLongPtr" || fn == "SetWindowLongPtr") {
        bool set = fn[0] == 'S';
        int index = signed32(arg(1));
        Word old = 0;
        if (index == -21 && main) {
            old = userData;
            if (set) userData = arg(2);
        } else if (index == -4 && main) {
            old = procedure;
            if (set) procedure = arg(2);
        } else if (index == -12 && item) {
            old = item->id;
            if (set) item->id = uint32_t(arg(2));
        } else if (index == -16 && (item || main)) {
            auto& style = item ? item->style : mainStyle;
            old = style;
            if (set) { style = uint32_t(arg(2)); changed(); }
        } else lastError = 87;
        return call(set ? 3 : 2, old);
    }
    if (fn == "SetWindowText" || fn == "GetWindowText" || fn == "GetWindowTextLength" ||
        fn == "SetDlgItemText" || fn == "GetDlgItemText" || fn == "SetDlgItemInt" || fn == "GetDlgItemInt") {
        bool dlg = fn.find("DlgItem") != string_view::npos;
        if (dlg) item = control(byId(arg(1)));
        unsigned first = dlg ? 2 : 1;
        bool valid = item || (main && !dlg);
        auto& contents = item ? item->text : window.title;
        if (fn == "SetDlgItemInt") {
            if (valid) {
                contents = arg(3) ? std::to_string(signed32(arg(2))) : std::to_string(uint32_t(arg(2)));
                changed();
            }
            return call(4, valid);
        }
        if (fn == "GetDlgItemInt") {
            char* end = nullptr;
            long num = std::strtol(contents.c_str(), &end, 10);
            bool ok = valid && end != contents.c_str() && (arg(3) || num >= 0);
            if (arg(2)) write(arg(2), 4, ok);
            return call(4, ok ? uint32_t(num) : 0);
        }
        if (fn == "GetWindowTextLength")
            return call(1, valid ? wide ? encodeWide(contents).size() / 2 : contents.size() : 0);
        if (name[0] == 'S') {
            if (valid) { contents = text(arg(first), wide); changed(); }
            return call(first + 1, valid);
        }
        return call(first + 2, valid ? putText(arg(first), contents, wide, unsigned(arg(first + 1))) : 0);
    }
    if (fn == "CheckDlgButton" || fn == "IsDlgButtonChecked") {
        item = control(byId(arg(1)));
        if (fn == "IsDlgButtonChecked") return call(2, item && item->checked);
        if (item) { item->checked = bool(arg(2)); changed(); }
        return call(3, item != nullptr);
    }
    if (fn == "MoveWindow" || fn == "SetWindowPos") {
        bool move = fn == "MoveWindow";
        unsigned i = move ? 1 : 2;
        unsigned flags = move ? 0 : unsigned(arg(6));
        if (item && !(flags & 2)) {
            item->x = std::clamp(int(signed32(arg(i))), -4096, 4096);
            item->y = std::clamp(int(signed32(arg(i + 1))), -4096, 4096);
        }
        if ((item || main) && !(flags & 1)) {
            int width = std::clamp(int(signed32(arg(i + 2))), 1, 2048);
            int height = std::clamp(int(signed32(arg(i + 3))), 1, 1536);
            if (item) { item->w = width; item->h = height; }
            else {
                if (mainStyle & 0xc00000) {
                    width = std::max(1, width - 16);
                    height = std::max(1, height - 39);
                }
                if (width == window.width && height == window.height) return call(move ? 6 : 7, 1);
                if (window.width != width || window.height != height) window.pixels.clear();
                window.width = width;
                window.height = height;
                for (auto& c : window.controls) if (c.status) { c.w = width; c.y = height - c.h; }
                post({Main, 5, 0, Word(width) | (Word(height) << 16)});
            }
        }
        changed();
        return call(move ? 6 : 7, item || main);
    }
    if (fn == "GetClientRect" || fn == "GetWindowRect") {
        Word dest = arg(1);
        int x = item && fn == "GetWindowRect" ? item->x : 0;
        int y = item && fn == "GetWindowRect" ? item->y : 0;
        write(dest, 4, x);
        write(dest + 4, 4, y);
        bool frame = main && fn == "GetWindowRect" && (mainStyle & 0xc00000);
        write(dest + 8, 4, x + (item ? item->w : window.width) + (frame ? 16 : 0));
        write(dest + 12, 4, y + (item ? item->h : window.height) + (frame ? 39 : 0));
        return call(2, main || item);
    }
    if (fn == "SendMessage" || fn == "SendDlgItemMessage" || fn == "DefWindowProc") {
        unsigned i = fn == "SendDlgItemMessage" ? 2 : 1;
        if (i == 2) { a = byId(arg(1)); item = control(a); main = false; }
        unsigned msg = uint32_t(arg(i));
        Word w = arg(i + 1), l = arg(i + 2);
        count = i + 3;
        if (main && fn != "DefWindowProc") {
            callback(modal.gate ? modal.proc : procedure, {Main, msg, w, l});
            return true;
        }
        if (!item && !main) return true;
        auto& content = item ? item->text : window.title;
        if (item && item->status) {
            if (msg == 0x401 || msg == 0x40b) {
                content = l ? text(l, msg == 0x40b, 2048) : string();
                changed();
                return call(i + 3, 1);
            }
            if (msg == 0x402 || msg == 0x40d) return call(i + 3, putText(l, content, msg == 0x40d, 2049));
            if (msg == 0x403 || msg == 0x40c) return call(i + 3, msg == 0x40c ? encodeWide(content).size() / 2 : content.size());
            if (msg == 0x404) return call(i + 3, w == 1);
        }
        if (msg == 12) { content = text(l, wide); result = 1; changed(); }
        else if (msg == 13) result = putText(l, content, wide, unsigned(w));
        else if (msg == 14) result = wide ? encodeWide(content).size() / 2 : content.size();
        else if (item && item->kind == ControlKind::Combo) result = comboMessage(*item, msg, w, l, wide);
        else if (item && msg == 0xf0) result = item->checked;
        else if (item && msg == 0xf1) { item->checked = bool(w); changed(); }
        else if (item && msg == 0xf5) post({Main, 0x111, item->id, a});
        else if (item && item->kind == ControlKind::Progress) {
            result = item->value;
            if (msg == 0x401) item->limit = std::max(1, int((l >> 16) & 65535));
            if (msg == 0x406) item->limit = std::clamp(int(signed32(l)), 1, 1000000);
            if (msg == 0x402) item->value = std::clamp(int(signed32(w)), 0, item->limit);
            changed();
        }
        return true;
    }
    if (fn == "InvalidateRect" || fn == "UpdateWindow" || fn == "RedrawWindow") {
        if (main) post({Main, 15});
        return call(fn == "InvalidateRect" ? 3 : fn == "RedrawWindow" ? 4 : 1, main || item);
    }
    if (fn == "ValidateRect") {
        for (size_t i = 0; i < queue.size(); ++i)
            if (queue[i].id == 15) { queue.erase(queue.begin() + i); break; }
        return call(2, main);
    }
    return drawCall(name, result, count);
}
}
