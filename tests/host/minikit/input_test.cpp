#include "kit.h"

TEST(focus_order)
{
    ui::begin();
    auto* w = window({300, 200});
    auto* all = w->setContent<VStack>(4.0f);
    auto* a = all->add<Probe>(Size{40, 20}, true);
    auto* hidden = all->add<Probe>(Size{40, 20}, true);
    auto* disabled = all->add<Probe>(Size{40, 20}, true);
    auto* row = all->add<HStack>();
    auto* b = row->add<Probe>(Size{40, 20}, true);
    auto* c = row->add<Probe>(Size{40, 20}, true);
    hidden->setVisible(false);
    disabled->setEnabled(false);
    w->show();
    ui::advance(0);
    CHECK(!w->focusedView());
    for (View* v : {a, b, c, a}) {
        ui::key("Tab");
        CHECK(w->focusedView() == v);
        CHECK(v->focusRingVisible());
    }
    ui::key("Shift+Tab");
    CHECK(w->focusedView() == c);
    // A click focuses without a ring.
    ui::click(b);
    CHECK(w->focusedView() == b);
    CHECK(b->focused());
    CHECK(!b->focusRingVisible());
    // The focus leaves views that disappear.
    b->setVisible(false);
    CHECK(w->focusedView() != b);
    a->focus();
    a->setEnabled(false);
    CHECK(w->focusedView() != a);
    c->focus();
    row->remove(c);
    CHECK(!w->focusedView());
}

TEST(hover_and_capture)
{
    ui::begin();
    auto* w = window({200, 100});
    auto* row = w->setContent<HStack>(0.0f);
    row->align = Align::Start;
    auto* a = row->add<Probe>(Size{100, 100});
    auto* b = row->add<Probe>(Size{100, 100});
    w->show();
    ui::moveTo(w, {10, 10});
    ui::moveTo(w, {150, 10});
    EQUAL(a->log, std::string("el"));
    EQUAL(b->log, std::string("e"));
    // All moves and the release go to the view that got the press.
    a->log = b->log = "";
    ui::press(w, {10, 10});
    w->d->pointerEvent([&] { auto e = message<luma_pointer>(LUMA_POINTER, w->d->id); e.kind = LUMA_POINTER_MOVE; e.x = 150; return e; }());
    CHECK(a->log.find('m') != std::string::npos);
    CHECK(b->log.find('m') == std::string::npos);
    ui::release(w, {150, 10});
    CHECK(a->log.find('u') != std::string::npos);
    CHECK(b->log.find('u') == std::string::npos);
    CHECK(b->hovered());
}

TEST(views_deleted_in_callbacks)
{
    ui::begin();
    auto* w = window({200, 100});
    auto* row = w->setContent<HStack>(0.0f);
    auto* a = row->add<Probe>(Size{50, 50}, true);
    a->onDown = [&] { row->removeAll(); };
    w->show();
    ui::click(w, {10, 50});
    EQUAL(row->children().size(), 0u);
    a = row->add<Probe>(Size{50, 50}, true);
    a->onKeyDown = [&] { a->removeFromParent(); };
    ui::advance(0);
    a->focus();
    ui::key("x");
    EQUAL(row->children().size(), 0u);
    // A button that removes its own container, in the middle of its click.
    auto* box = row->add<VStack>();
    int clicks = 0;
    auto* b = box->add<Button>("Remove", [&] { clicks++; row->remove(box); });
    ui::advance(0);
    ui::click(b);
    EQUAL(clicks, 1);
    EQUAL(row->children().size(), 0u);
    ui::advance(500);
}

TEST(window_closed_in_callbacks)
{
    ui::begin();
    int closed = 0;
    for (int kind = 0; kind < 3; kind++) {
        auto* w = window({200, 100});
        auto* b = w->setContent<Probe>(Size{50, 50}, true);
        b->takeKeys = true;
        w->onClosed = [&] { closed++; };
        w->show();
        ui::advance(0);
        if (kind == 0) b->onDown = [w] { w->close(); };
        if (kind == 1) b->onUp = [w] { w->destroy(); };
        if (kind == 2) b->onKeyDown = [w] { w->destroy(); };
        if (kind < 2) ui::click(w, {10, 10});
        else b->focus(), ui::key("Enter");
        EQUAL(closed, kind + 1);
        EQUAL(allWindows().size(), 0u);
    }
    // Refused: the window stays.
    auto* w = window({200, 100});
    w->onClose = [] { return false; };
    w->show();
    w->close();
    ui::advance(0);
    EQUAL(allWindows().size(), 1u);
    w->destroy();
    ui::advance(0);
    EQUAL(allWindows().size(), 0u);
}

TEST(shortcuts)
{
    ui::begin();
    auto* w = window({200, 100});
    auto* b = w->setContent<Probe>(Size{50, 50}, true);
    std::string log;
    w->addShortcut("Ctrl+S", [&] { log += "s"; });
    w->addShortcut("Ctrl+Shift+S", [&] { log += "S"; });
    w->addShortcut("F5", [&] { log += "5"; });
    w->onKey = [&](const KeyEvent& e) { log += "k"; return e.code == KEY_J; };
    w->show();
    b->focus();
    ui::key("Ctrl+S");
    ui::key("Ctrl+Shift+S");
    ui::key("F5");
    EQUAL(log, std::string("sS5"));
    ui::key("j");
    EQUAL(log, std::string("sS5k"));
    // Another layout: the key S types a Cyrillic letter, the base stays 's'.
    auto e = message<luma_key>(LUMA_KEY, w->d->id);
    e.code = KEY_S;
    e.sym = 0x456;
    e.base = 's';
    e.mods = LUMA_MOD_CTRL;
    e.down = 1;
    strcpy(e.text, "\xd1\x96");
    w->d->keyEvent(e);
    EQUAL(log, std::string("sS5ks"));
    EQUAL(Shortcut("Ctrl+Shift+S").display(), std::string("Ctrl+Shift+S"));
    CHECK(Shortcut("Ctrl++"));
    CHECK(!Shortcut("Nonsense+Q+"));
    CHECK(!Shortcut(""));
}

TEST(default_and_cancel_buttons)
{
    ui::begin();
    auto* w = window({300, 100});
    auto* all = w->setContent<VStack>();
    auto* field = all->add<TextField>("");
    std::string log;
    auto* no = all->add<Button>("No", [&] { log += "n"; });
    auto* yes = all->add<Button>("Yes", [&] { log += "y"; }, ButtonStyle::Primary);
    w->setDefaultButton(yes);
    w->setCancelButton(no);
    w->show();
    field->focus();
    ui::key("Enter");
    ui::key("Escape");
    EQUAL(log, std::string("yn"));
    yes->setEnabled(false);
    ui::key("Enter");
    EQUAL(log, std::string("yn"));
}

TEST(tooltips)
{
    ui::begin();
    auto* w = window({200, 100});
    auto* row = w->setContent<HStack>();
    row->add<Probe>(Size{50, 50})->tooltip = "Explains";
    w->show();
    ui::moveTo(w, {10, 50});
    ui::advance(300);
    EQUAL(ui::popups().size(), 0u);
    ui::advance(500);
    EQUAL(ui::popups().size(), 1u);
    picture(ui::popups().at(0), "tooltip");
    ui::press(w, {10, 50});
    ui::release(w, {10, 50});
    ui::advance(10);
    EQUAL(ui::popups().size(), 0u);
}

TEST(damage_only_where_needed)
{
    ui::begin();
    auto* w = window({400, 300});
    auto* row = w->setContent<HStack>(0.0f);
    row->align = Align::Start;
    auto* a = row->add<Probe>(Size{40, 20});
    auto* b = row->add<Probe>(Size{40, 20});
    w->show();
    w->snapshot();
    ui::clearDamage(w);
    EQUAL(ui::damagedPixels(w), 0);
    a->invalidate();
    CHECK(ui::damagedPixels(w) >= 40 * 20 && ui::damagedPixels(w) <= 46 * 26);
    a->invalidate(Rect{0, 0, 10, 10});
    CHECK(ui::damagedPixels(w) >= 40 * 20 && ui::damagedPixels(w) <= 46 * 26);
    ui::clearDamage(w);
    b->invalidate(Rect{-50, -50, 60, 60});          // clipped to nothing outside the window
    CHECK(ui::damagedPixels(w) <= 60 * 60);
    // Moving a view damages the old and the new place.
    ui::clearDamage(w);
    a->size.w = 60;
    a->relayout();
    CHECK(ui::damagedPixels(w) >= 60 * 20 + 20 * 20);
    CHECK(ui::damagedPixels(w) < 400 * 300 / 2);
    // Hidden views and same-value changes cause no work.
    a->setVisible(false);
    ui::advance(0);
    ui::clearDamage(w);
    a->invalidate();
    a->setVisible(false);
    b->setOpacity(1);
    EQUAL(ui::damagedPixels(w), 0);
}

struct DropTarget : Probe {
    std::string got;
    int dragOver(const DragEvent& e) override
    {
        log += "o";
        return e.data->has("text/plain") ? DropCopy : DropNone;
    }
    void dragLeave() override { log += "x"; }
    int dropped(const DragEvent& e) override { got = *e.data->get("text/plain"); return DropCopy; }
};
TEST(drops)
{
    ui::begin();
    auto* w = window({200, 100});
    auto* row = w->setContent<HStack>(0.0f);
    auto* t = row->add<DropTarget>();
    row->add<Probe>();
    w->show();
    EQUAL(ui::dropOn(w, {10, 50}, DataBundle::text("hello")), static_cast<int>(DropCopy));
    EQUAL(t->got, std::string("hello"));
    EQUAL(ui::dropOn(w, {60, 50}, DataBundle::text("hello")), static_cast<int>(DropNone));
    DataBundle other;
    other.set("image/png", "x");
    EQUAL(ui::dropOn(w, {10, 50}, other), static_cast<int>(DropNone));
    EQUAL(t->got, std::string("hello"));
}
