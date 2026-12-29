#include "engine.h"

namespace wincompat
{
Control* Process::control(Word handle)
{
    return handle >= First && handle - First < window.controls.size() ? &window.controls[size_t(handle - First)] : nullptr;
}

bool Process::userCall(const string& name, Word& result, unsigned& count)
{
    const bool wide = name.back() == 'W';
    string_view fn(name);
    if (wide || name.back() == 'A') fn.remove_suffix(1);
    auto call = [&](unsigned n, Word v) {
        count = n;
        result = v;
        return true;
    };
    Word a = arg(0);
    if (fn == "LoadString") return resourceCall(name, result, count);
    if (fn == "DialogBoxParam" || fn == "DialogBoxIndirectParam") {
        count = 5;
        return dialogCall(fn == "DialogBoxIndirectParam", wide, result);
    }
    if (fn == "EndDialog") {
        if (!modal.gate || a != Main) return call(2, 0);
        modal.ending = true;
        modal.result = arg(1);
        return call(2, 1);
    }
    if (fn == "MessageBox" || fn == "MessageBoxEx") {
        if (answer) {
            unsigned choice = unsigned(answer);
            answer = 0;
            dialog = {};
            return call(fn == "MessageBox" ? 4 : 5, choice);
        }
        dialog = {text(arg(2), wide, 512), text(arg(1), wide), unsigned(arg(3))};
        if (state == State::Running) state = State::Dialog;
        return true;
    }
    if (fn == "LoadCursor" || fn == "LoadIcon") {
        Word id = arg(1);
        return call(2, !a && id <= 65535 ? 0x10000 + id : 0);
    }
    if (fn == "RegisterClass" || fn == "RegisterClassEx") {
        bool ext = fn == "RegisterClassEx";
        Word proc = pointer(a + (ext ? 8 : ptr()));
        Word label = pointer(a + (info.x64 ? 64 : ext ? 40 : 36));
        if (!proc || !label || procedure) { lastError = 1410; return call(1, 0); }
        procedure = proc;
        className = lower(text(label, wide, 512));
        classAtom = 0xc001;
        return call(1, classAtom);
    }
    if (fn == "UnregisterClass") {
        if (window.exists) return call(2, 0);
        procedure = classAtom = 0;
        className.clear();
        return call(2, 1);
    }
    if (fn == "CreateWindowEx") {
        Word type = arg(1);
        string cls = type > 65535 ? lower(text(type, wide, 512)) : string();
        string title = arg(2) > 65535 ? text(arg(2), wide, 4096) : string();
        unsigned style = unsigned(arg(3));
        int width = signed32(arg(6)), height = signed32(arg(7));
        if (style & 0x40000000) {
            if (arg(8) != Main || !window.exists) { lastError = 1400; return call(12, 0); }
            if (window.controls.size() >= MaxControls) return fail("Window control limit reached");
            Control item;
            item.id = uint32_t(arg(9));
            item.text = std::move(title);
            item.style = style;
            item.visible = style & 0x10000000;
            item.enabled = !(style & 0x08000000);
            item.x = std::clamp(int(signed32(arg(4))), -4096, 4096);
            item.y = std::clamp(int(signed32(arg(5))), -4096, 4096);
            item.w = std::clamp(width, 1, 4096);
            item.h = std::clamp(height, 1, 4096);
            Word handle = First + window.controls.size();
            if (!appendControl(std::move(item), type, cls)) return false;
            changed();
            return call(12, handle);
        }
        if (window.exists) return fail("Only one top-level window is supported");
        if (!procedure || (type != classAtom && cls != className)) { lastError = 1407; return call(12, 0); }
        window.exists = true;
        mainStyle = style;
        userData = 0;
        window.modal = false;
        ++window.generation;
        window.initialFocus = -1;
        window.title = std::move(title);
        window.menu = unsigned(arg(9));
        ++window.menuRevision;
        window.controls.clear();
        window.pixels.clear();
        window.drawing.clear();
        screen = {};
        window.visible = style & 0x10000000;
        window.width = width > 0 ? std::clamp(width - ((style & 0xc00000) ? 16 : 0), 80, 2048) : 480;
        window.height = height > 0 ? std::clamp(height - ((style & 0xc00000) ? 39 : 0), 60, 1536) : 320;
        if (!createStruct) createStruct = reserve(96);
        if (!createStruct) return fail("Not enough memory for CREATESTRUCT");
        for (unsigned i = 0; i < 4; ++i) setPointer(createStruct + ptr() * i, arg(11 - i));
        for (unsigned i = 0; i < 5; ++i) write(createStruct + ptr() * 4 + i * 4, 4, arg(7 - i));
        Word at = createStruct + ptr() * 4 + (info.x64 ? 24 : 20);
        setPointer(at, arg(2));
        setPointer(at + ptr(), type);
        write(at + ptr() * 2, 4, a);
        changed();
        callback(procedure, {Main, 1, 0, createStruct}, false);
        if (window.visible) { post({Main, 5, 0, Word(window.width) | (Word(window.height) << 16)}); post({Main, 15}); }
        return call(12, Main);
    }
    if (fn == "GetMessage" || fn == "PeekMessage") {
        bool peek = fn == "PeekMessage";
        Word target = arg(1);
        uint32_t lo = uint32_t(arg(2)), hi = uint32_t(arg(3));
        for (size_t i = 0; i < queue.size(); ++i) {
            auto m = queue[i];
            if (m.id != 18 && ((target && target != m.target) || ((lo || hi) && (m.id < lo || m.id > hi)))) continue;
            if (!peek || (arg(4) & 1)) queue.erase(queue.begin() + i);
            setPointer(a, m.target);
            write(a + ptr(), 4, m.id);
            setPointer(a + ptr() * 2, m.w);
            setPointer(a + ptr() * 3, m.l);
            write(a + ptr() * 4, 4, ticks);
            write(a + ptr() * 4 + 4, 4, messageX);
            write(a + ptr() * 4 + 8, 4, messageY);
            write(a + ptr() * 4 + 12, 4, 0);
            return call(peek ? 5 : 4, peek || m.id != 18);
        }
        if (peek) return call(5, 0);
        if (state == State::Running) state = State::Messages;
        return true;
    }
    if (fn == "WaitMessage") {
        if (queue.empty() && state == State::Running) state = State::Messages;
        return call(0, 1);
    }
    if (fn == "TranslateMessage") {
        Word id = read(a + ptr(), 4);
        return call(1, id >= 0x100 && id <= 0x109);
    }
    if (fn == "DispatchMessage") {
        Message m{pointer(a), uint32_t(read(a + ptr(), 4)), pointer(a + ptr() * 2), pointer(a + ptr() * 3)};
        if (m.id == 275 && m.l) callback(m.l, {m.target, m.id, m.w, uint32_t(ticks)}, false);
        else if (m.target == Main && procedure) callback(procedure, m);
        return call(1, 0);
    }
    if (fn == "PostQuitMessage") { post({0, 18, a}); return call(1, 0); }
    if (fn == "PostMessage") {
        if (a != Main && a) return call(4, 0);
        post({a, uint32_t(arg(1)), arg(2), arg(3)});
        return call(4, 1);
    }
    if (fn == "DefWindowProc" || fn == "DestroyWindow" || fn == "CloseWindow") {
        bool def = fn == "DefWindowProc";
        unsigned msg = def ? unsigned(arg(1)) : 16;
        if (msg == 16 && a == Main && window.exists && !destroying) {
            window.visible = false;
            destroying = callbacks.size() + 1;
            timers.clear();
            queue.clear();
            changed();
            callback(procedure, {Main, 2}, false);
        } else if (msg == 16 && control(a)) {
            control(a)->visible = control(a)->enabled = false;
            changed();
        }
        if (msg == 12 || msg == 13 || msg == 14) return windowCall(name, result, count);
        return call(def ? 4 : 1, def ? msg == 129 : 1);
    }
    if (fn == "SetTimer" || fn == "KillTimer") {
        Word id = arg(1);
        if (!id && fn == "SetTimer") id = nextTimer++;
        for (size_t i = 0; i < timers.size(); ++i) {
            if (timers[i].id != id) continue;
            timers.erase(timers.begin() + i);
            if (fn == "KillTimer") return call(2, 1);
            break;
        }
        if (fn == "KillTimer") return call(2, 0);
        if (timers.size() >= 32) return call(4, 0);
        uint32_t interval = std::clamp(uint32_t(arg(2)), 10u, 0x7fffffffu);
        timers.push_back({id, arg(3), interval, ticks + interval});
        return call(4, id);
    }
    if (fn == "wsprintf" || fn == "wvsprintf") {
        string s = format(arg(1), wide, 2, fn == "wvsprintf" ? arg(2) : 0);
        return call(fn == "wvsprintf" ? 3 : 0, putText(a, s, wide, 1024));
    }
    if (inputCall(fn, result, count) || menuCall(fn, wide, result, count) || rectCall(fn, wide, result, count)) return true;
    return windowCall(name, result, count);
}
}
