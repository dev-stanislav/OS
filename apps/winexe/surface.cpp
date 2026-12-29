#include "surface.h"
#include <cmath>

namespace winexe
{
using wincompat::ControlKind;
using wincompat::Drawing;

namespace
{
unsigned virtualKey(const KeyEvent& e)
{
    if (e.base >= 'a' && e.base <= 'z') return e.base - 32;
    if (e.base >= '0' && e.base <= '9') return e.base;
    if (e.code >= KEY_F1 && e.code <= KEY_F10) return 112 + e.code - KEY_F1;
    switch (e.code) {
    case KEY_BACKSPACE: return 8;
    case KEY_TAB: return 9;
    case KEY_KPENTER: case KEY_ENTER: return 13;
    case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: return 16;
    case KEY_LEFTCTRL: case KEY_RIGHTCTRL: return 17;
    case KEY_LEFTALT: case KEY_RIGHTALT: return 18;
    case KEY_ESC: return 27;
    case KEY_SPACE: return 32;
    case KEY_END: return 35;
    case KEY_HOME: return 36;
    case KEY_LEFT: return 37;
    case KEY_UP: return 38;
    case KEY_RIGHT: return 39;
    case KEY_DOWN: return 40;
    case KEY_INSERT: return 45;
    case KEY_DELETE: return 46;
    default: return e.base;
    }
}

void ellipse(Painter& p, Rect r, const Drawing& d)
{
    auto center = r.center();
    float rx = r.w / 2, ry = r.h / 2;
    if (rx == ry && d.fill) {
        if (d.color) p.circle(center, rx, d.color);
        if (d.fill) p.circle(center, std::max(0.f, rx - (d.color ? d.thickness : 0)), d.fill);
        return;
    }
    auto half = [](float x, float y, float dy) {
        if (x <= 0 || y <= 0 || std::fabs(dy) >= y) return 0.f;
        return x * std::sqrt(1 - dy * dy / (y * y));
    };
    for (int y = 0; y < r.h; ++y) {
        float dy = y + .5f - ry;
        float side = half(rx, ry, dy);
        float inside = d.color ? half(rx - d.thickness, ry - d.thickness, dy) : side;
        if (d.color) {
            p.hline(center.x - side, r.y + y, side - inside, d.color);
            p.hline(center.x + inside, r.y + y, side - inside, d.color);
        }
        if (inside && d.fill) p.hline(center.x - inside, r.y + y, 2 * inside, d.fill);
    }
}
}

Surface::Surface(wincompat::Runtime& runtime, std::function<void()> action)
    : run(runtime), resume(std::move(action))
{
    focusable = true;
    clips = true;
}

Point Surface::origin() const
{
    auto& w = run.window();
    return {std::max(0.f, (bounds().w - w.width) * .5f), std::max(0.f, (bounds().h - w.height) * .5f)};
}

Size Surface::measure(Size)
{
    return {float(run.window().width), float(run.window().height)};
}

void Surface::reset()
{
    removeAll();
    controls.clear();
    types.clear();
    revision = 0;
    generation = 0;
}

View* Surface::initialFocus()
{
    auto i = run.window().initialFocus;
    return i >= 0 && size_t(i) < controls.size() ? controls[i] : this;
}

void Surface::sync()
{
    auto& w = run.window();
    if (revision == w.revision) return;
    if (generation != w.generation || controls.size() > w.controls.size()) reset();
    auto type = [](const wincompat::Control& item) {
        return unsigned(item.kind) | ((item.kind == ControlKind::Edit && (item.style & 4)) ? 256u : 0u);
    };
    for (unsigned i = 0; i < types.size(); ++i) {
        if (types[i] == type(w.controls[i])) continue;
        reset();
        break;
    }
    revision = w.revision;
    generation = w.generation;
    if (w.controls.empty() && controls.empty()) {
        invalidate();
        return;
    }
    Button *primary = nullptr, *cancel = nullptr;
    for (unsigned i = 0; i < w.controls.size(); ++i) {
        auto& c = w.controls[i];
        if (i == controls.size()) {
            View* view = nullptr;
            switch (c.kind) {
            case ControlKind::Button: {
                auto style = (c.style & 15) == 1 ? ButtonStyle::Primary : ButtonStyle::Normal;
                view = add<Button>(c.text, [this, i] { run.click(i); resume(); }, style);
                break;
            }
            case ControlKind::Check:
                view = add<Checkbox>(c.text, c.checked, [this, i](bool) { run.click(i); resume(); });
                break;
            case ControlKind::Edit: {
                if (c.style & 4) {
                    auto* editor = add<TextView>();
                    editor->font = {15};
                    editor->readOnly = c.style & 0x800;
                    editor->onChange = [this, editor, i] {
                        string text = editor->text();
                        if (text.size() > 32768) {
                            editor->setText(run.window().controls[i].text);
                            return;
                        }
                        run.edit(i, text);
                        resume();
                    };
                    view = editor;
                    break;
                }
                auto* input = add<TextField>(c.text);
                input->maxLength = 4096;
                input->secure = c.style & 32;
                input->onChange = [this, i](const string& s) { run.edit(i, s); resume(); };
                view = input;
                break;
            }
            case ControlKind::Progress: view = add<ProgressBar>(); break;
            case ControlKind::Combo:
                view = add<ComboBox>(c.options, c.selected, [this, i](int selected) {
                    run.choose(i, selected);
                    resume();
                });
                break;
            case ControlKind::Group: case ControlKind::Label: {
                auto* label = add<Label>(c.text, Font{14}, 0xff20304c);
                label->align = (c.style & 15) == 1 ? TextAlign::Center :
                               (c.style & 15) == 2 ? TextAlign::Right : TextAlign::Left;
                label->wrap = c.h > 42 && c.kind == ControlKind::Label;
                view = label;
                break;
            }
            }
            controls.push_back(view);
            types.push_back(type(c));
        }
        auto* v = controls[i];
        v->setVisible(c.visible);
        v->setEnabled(c.enabled && !(c.kind == ControlKind::Edit && (c.style & 0x800)));
        switch (c.kind) {
        case ControlKind::Button: {
            auto* button = static_cast<Button*>(v);
            button->setTitle(c.text);
            if (c.visible && (c.style & 15) == 1) primary = button;
            if (w.modal && c.visible && c.id == 2) cancel = button;
            break;
        }
        case ControlKind::Check: static_cast<Checkbox*>(v)->setChecked(c.checked); break;
        case ControlKind::Edit: {
            if (c.style & 4) {
                auto* editor = static_cast<TextView*>(v);
                if (editor->text() != c.text) editor->setText(c.text);
            } else {
                auto* input = static_cast<TextField*>(v);
                if (input->text() != c.text) input->setText(c.text);
            }
            break;
        }
        case ControlKind::Progress: static_cast<ProgressBar*>(v)->setValue(double(c.value) / c.limit); break;
        case ControlKind::Combo: {
            auto* combo = static_cast<ComboBox*>(v);
            if (combo->options() != c.options) combo->setOptions(c.options, c.selected);
            else combo->select(c.selected);
            break;
        }
        default: {
            auto* label = static_cast<Label*>(v);
            Font font = c.kind == ControlKind::Group ? Font{14, Weight::SemiBold} : Font{14};
            if (c.h >= 34 && c.kind == ControlKind::Label) {
                Font large{21, Weight::SemiBold};
                if (textSize(c.text, large).w < c.w - 4) font = large;
            }
            label->setFont(font);
            label->setText(c.text);
            break;
        }
        }
    }
    if (window()) {
        window()->setDefaultButton(primary);
        window()->setCancelButton(cancel);
    }
    relayout();
    invalidate();
}

void Surface::arrange()
{
    Point origin = this->origin();
    for (size_t i = 0; i < controls.size() && i < run.window().controls.size(); ++i) {
        auto& c = run.window().controls[i];
        Rect r{origin.x + c.x, origin.y + c.y, float(c.w), float(c.h)};
        if (c.status) r = {r.x + 6, r.y, std::max(1.f, r.w - 12), r.h};
        if (c.kind == ControlKind::Edit && (c.style & 4)) r = r.inset(1);
        if (c.kind == ControlKind::Combo) r.h = std::min(32.f, r.h);
        if (c.kind == ControlKind::Group) r = {r.x + 12, r.y, r.w - 24, 20};
        controls[i]->setFrame(r);
    }
}

void Surface::paint(Painter& p)
{
    const auto& w = run.window();
    auto offset = origin();
    p.fill(bounds(), w.background);
    p.save();
    p.translate(offset.x, offset.y);
    p.clip({0, 0, float(w.width), float(w.height)});
    if (!w.pixels.empty()) p.bitmap(w.pixels.data(), w.width, w.height, {0, 0, float(w.width), float(w.height)});
    for (auto& d : w.drawing) {
        Rect r{float(d.x), float(d.y), float(d.x2 - d.x), float(d.y2 - d.y)};
        if (d.kind == Drawing::Text) {
            Font font{float(d.fontSize), d.bold ? Weight::SemiBold : Weight::Regular};
            if (r.w <= 0) r.w = std::max(1.f, font.width(d.text) + 2);
            if (r.h <= 0) r.h = 20;
            if (d.fill) p.fill(r, d.fill);
            p.text(d.text, r, font, d.color);
        } else if (d.kind == Drawing::Line) {
            if (d.color) p.line({r.x, r.y}, {float(d.x2), float(d.y2)}, float(d.thickness), d.color);
        } else if (!r.empty()) {
            if (d.kind == Drawing::Ellipse) ellipse(p, r, d);
            else {
                if (d.fill) p.fill(r, d.fill);
                if (d.color && d.kind == Drawing::Box) p.stroke(r, 0, float(d.thickness), d.color);
            }
        }
    }
    for (const auto& c : w.controls) {
        if (!c.visible) continue;
        if (c.kind == ControlKind::Group) {
            p.stroke({float(c.x), float(c.y + 8), float(c.w), float(c.h - 8)}, 8, 1, 0xffccd2db);
            auto width = std::min(float(c.w - 16), textSize(c.text, {14, Weight::SemiBold}).w + 8);
            if (width > 0 && !c.text.empty()) p.fill({float(c.x + 8), float(c.y + 6), width, 5}, w.background);
        }
        if (c.kind == ControlKind::Edit && (c.style & 4))
            p.stroke({float(c.x), float(c.y), float(c.w), float(c.h)}, 1, 1, 0xffbdc6d9);
    }
    p.restore();
}

bool Surface::mouseDown(const MouseEvent& e)
{
    if (e.button < 1 || e.button > 3) return false;
    focus();
    auto o = origin();
    run.mouse(int(e.pos.x - o.x), int(e.pos.y - o.y), true, e.button);
    resume();
    return true;
}

void Surface::mouseUp(const MouseEvent& e)
{
    auto o = origin();
    run.mouse(int(e.pos.x - o.x), int(e.pos.y - o.y), false, e.button);
    resume();
}

void Surface::mouseMove(const MouseEvent& e)
{
    auto o = origin();
    run.move(int(e.pos.x - o.x), int(e.pos.y - o.y));
    resume();
}

void Surface::focusChanged(bool focused)
{
    View::focusChanged(focused);
    if (!focused) {
        run.releaseKeys();
        resume();
    }
}

bool Surface::keyDown(const KeyEvent& e)
{
    if (run.window().modal && (e.code == KEY_ENTER || e.code == KEY_KPENTER || e.code == KEY_ESC)) return false;
    if (e.code == KEY_ENTER || e.code == KEY_KPENTER) {
        for (const auto& item : run.window().controls)
            if (item.kind == ControlKind::Button && item.visible && item.enabled && (item.style & 15) == 1) return false;
    }
    unsigned vk = virtualKey(e);
    if (e.mods.super || ((e.mods.ctrl || e.mods.alt) && vk != 17 && vk != 18) || e.code == KEY_TAB) return false;
    if (!vk && e.text.empty()) return false;
    run.key(vk, true, e.text.size() == 1 ? static_cast<unsigned char>(e.text[0]) : 0);
    resume();
    return true;
}

void Surface::keyUp(const KeyEvent& e)
{
    if (unsigned code = virtualKey(e)) { run.key(code, false); resume(); }
}
}
