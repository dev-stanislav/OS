// Buttons and friends with mouse and keyboard.
#include "ui.h"

TEST(button_input)
{
    ui::begin();
    int clicks = 0;
    auto* b = show<Button>({200, 80}, "OK", [&] { clicks++; });
    b->layout.align = Align::Start;
    ui::click(b);
    EQUAL(clicks, 1);
    Rect r = b->frameInWindow();
    ui::press(b->window(), r.center());
    ui::moveTo(b->window(), {-20, -20});
    ui::release(b->window(), {-20, -20});
    EQUAL(clicks, 1);                       // let go elsewhere
    b->focus();
    ui::key("Space");
    ui::key("Enter");
    EQUAL(clicks, 3);
    b->setEnabled(false);
    ui::click(b);
    b->click();
    EQUAL(clicks, 3);
}
TEST(button_may_close_its_window)
{
    ui::begin();
    auto* b = show<Button>({200, 80}, "Close", nullptr);
    b->onClick = [b] { b->window()->close(); };
    ui::click(b);
    ui::advance(500);
}
TEST(checkbox_and_switch)
{
    ui::begin();
    auto* w = Window::create({.title = "Test", .size = {300, 200}});
    auto* box = w->setContent<VStack>(8, Insets(10));
    box->align = Align::Start;
    bool value = false;
    int calls = 0;
    auto* c = box->add<Checkbox>("Check", false, [&](bool v) { value = v; calls++; });
    auto* s = box->add<Switch>(false, [&](bool v) { value = v; calls++; });
    w->show();
    ui::click(c);
    CHECK(c->checked() && value);
    c->mixed = true;
    ui::click(c);
    CHECK(!c->mixed);
    c->focus();
    ui::key("Space");
    EQUAL(calls, 3);
    c->setChecked(true);
    EQUAL(calls, 3);
    ui::key("Tab");
    CHECK(s->focused());
    ui::key("Space");
    CHECK(s->on() && value);
    ui::click(s);
    CHECK(!s->on());
    EQUAL(calls, 5);
}
TEST(radio_and_segments)
{
    ui::begin();
    auto* w = Window::create({.title = "Test", .size = {400, 200}});
    auto* box = w->setContent<VStack>(8, Insets(10));
    box->align = Align::Start;
    int last = -1;
    auto* r = box->add<RadioGroup>(std::vector<std::string>{"A", "B", "C"}, 0, [&](int i) { last = i; });
    auto* s = box->add<SegmentedControl>(std::vector<SegmentedControl::Segment>{{"One", {}, ""}, {"Two", {}, ""}, {"Three", {}, ""}},
                                         0, [&](int i) { last = i; });
    w->show();
    ui::advance(0);
    Rect f = r->frameInWindow();
    ui::click(w, {f.x + 8, f.y + f.h * 5 / 6});
    EQUAL(last, 2);
    r->focus();
    ui::key("Up");
    EQUAL(r->selected(), 1);
    s->focus();
    ui::key("Right");
    EQUAL(s->selected(), 1);
    EQUAL(last, 1);
    ui::key("End");
    EQUAL(s->selected(), 2);
    f = s->frameInWindow();
    ui::click(w, {f.x + 10, f.center().y});
    EQUAL(s->selected(), 0);
}
TEST(slider_input)
{
    ui::begin();
    double value = -1, committed = -1;
    auto* s = show<Slider>({320, 80}, 0, 100, 50, [&](double v) { value = v; });
    s->onCommit = [&](double v) { committed = v; };
    s->step = 5;
    s->focus();
    ui::key("Right");
    EQUAL(value, 55.0);
    EQUAL(committed, 55.0);
    ui::key("Home");
    EQUAL(s->value(), 0.0);
    ui::key("End");
    EQUAL(s->value(), 100.0);
    Rect f = s->frameInWindow();
    ui::drag(s->window(), {f.right() - 9, f.center().y}, {f.center().x, f.center().y});
    EQUAL(s->value(), 50.0);
    EQUAL(committed, 50.0);
    s->setValue(1000);
    EQUAL(s->value(), 100.0);
}
TEST(stepper_input)
{
    ui::begin();
    auto* w = Window::create({.title = "Test", .size = {300, 100}});
    auto* box = w->setContent<HStack>(8, Insets(10));
    int value = 0;
    auto* s = box->add<Stepper>(0, 20, 5, [&](int v) { value = v; });
    w->show();
    ui::advance(0);
    Rect f = s->frameInWindow();
    ui::click(w, {f.right() - 8, f.center().y});
    EQUAL(value, 6);
    ui::press(w, {f.right() - 8, f.center().y});    // held: counts on, stops at the limit
    ui::advance(4000);
    ui::release(w, {f.right() - 8, f.center().y});
    EQUAL(value, 20);
    s->focus();
    ui::key("Down");
    EQUAL(value, 19);
    ui::type("12");
    ui::key("Enter");
    EQUAL(s->value(), 12);
    ui::type("999");
    ui::key("Enter");
    EQUAL(s->value(), 20);
}
TEST(combobox_menu)
{
    ui::begin();
    auto* w = Window::create({.title = "Test", .size = {300, 200}});
    auto* box = w->setContent<VStack>(8, Insets(10));
    box->align = Align::Start;
    int value = -1;
    auto* c = box->add<ComboBox>(std::vector<std::string>{"Alpha", "Beta", "Gamma"}, 1, [&](int i) { value = i; });
    w->show();
    ui::click(c);
    EQUAL(ui::popups().size(), 1u);
    picture(ui::popups()[0], "combobox-menu");
    ui::key("Up");                          // from the bottom
    ui::key("Enter");
    ui::advance(300);
    EQUAL(ui::popups().size(), 0u);
    EQUAL(value, 2);
    auto* b = box->add<Button>("Next", [&] { value = 99; });
    ui::click(b);                           // the first click after a menu counts
    EQUAL(value, 99);
    c->focus();
    ui::type("a");                          // by its first letter
    EQUAL(c->selected(), 0);
    ui::key("Space");
    EQUAL(ui::popups().size(), 1u);
    ui::key("Escape");
    ui::advance(300);
    EQUAL(c->selected(), 0);
}
TEST(animations_rest)
{
    // Nothing is painted for a window full of controls that do nothing.
    ui::begin();
    auto* w = Window::create({.title = "Test", .size = {300, 200}});
    auto* box = w->setContent<VStack>(8, Insets(10));
    auto* bar = box->add<ProgressBar>(-1.0);
    auto* spinner = box->add<Spinner>();
    box->add<Switch>(true);
    box->add<TextField>("text");
    w->show();
    ui::advance(500);
    ui::clearDamage(w);
    ui::advance(100);
    CHECK(ui::damagedPixels(w) > 0);
    CHECK(ui::damagedPixels(w) < 300 * 60);
    bar->setValue(0.5);
    spinner->setVisible(false);
    ui::advance(1500);
    ui::clearDamage(w);
    ui::advance(3000);
    EQUAL(ui::damagedPixels(w), 0);
}
TEST(label_copies)
{
    ui::begin();
    auto* w = Window::create({.title = "Test", .size = {300, 100}});
    auto* box = w->setContent<VStack>(8, Insets(10));
    box->align = Align::Start;
    auto* l = box->add<Label>("serial 1234");
    l->selectable = true;
    w->show();
    ui::click(l, 1, 3);
    ui::key("Ctrl+C");
    std::string got;
    clipboard::getText([&](std::string s) { got = s; });
    ui::advance(0);
    EQUAL(got, "serial 1234");
}
TEST(graph_limits)
{
    ui::begin();
    auto* g = show<GraphView>({300, 150}, 50);
    int a = g->addSeries("A", theme().accent);
    g->window()->snapshot();                // without samples
    for (int i = 0; i < 1000; i++) g->push(a, i % 7);
    g->push(a, 1.0 / 0.0);
    g->push(99, 1);                         // no such series
    g->window()->snapshot();
}
// Focus rings, hover and pressed states, for the eye.
TEST(states)
{
    for (bool dark : {false, true}) {
        ui::begin({.dark = dark, .scale = 2});
        auto* w = Window::create({.title = "Focus", .size = {420, 360}});
        auto* box = w->setContent<VStack>(12, Insets(16));
        box->align = Align::Start;
        std::vector<View*> all;
        auto* row = box->add<HStack>(14);
        all.push_back(row->add<Button>("Open"));
        all.push_back(row->add<Button>("Save", nullptr, ButtonStyle::Primary));
        all.push_back(row->add<Button>("Learn more", nullptr, ButtonStyle::Link));
        all.push_back(row->add<Checkbox>("Grid", true));
        row = box->add<HStack>(14);
        all.push_back(row->add<Switch>(true));
        auto* slider = row->add<Slider>(0, 100, 60);
        slider->layout.width = 110;
        all.push_back(slider);
        all.push_back(row->add<SegmentedControl>(std::vector<SegmentedControl::Segment>{{"Day", {}, ""}, {"Week", {}, ""}}));
        row = box->add<HStack>(14);
        all.push_back(row->add<ComboBox>(std::vector<std::string>{"By name"}));
        all.push_back(row->add<Stepper>(0, 9, 4));
        all.push_back(row->add<ColorWell>(theme().accent));
        row = box->add<HStack>(14);
        all.push_back(row->add<RadioGroup>(std::vector<std::string>{"Small", "Large"}, 1));
        auto* field = row->add<TextField>("Olena");
        field->layout.width = 150;
        all.push_back(field);
        w->show();
        ui::advance(0);
        for (size_t i = 0; i < all.size(); i++) {
            ui::key("Tab");
            CHECK(all[i]->focused());
            ui::advance(300);
            if (i == 0 || i == 1 || i == 4 || i == 5 || i == 6 || i == 9 || i == 10 || i == 11)
                picture(w, "states-" + std::to_string(i) + (dark ? "-dark" : "-light"));
        }
        ui::press(w, all[0]->frameInWindow().center());
        ui::advance(300);
        picture(w, std::string("states-pressed") + (dark ? "-dark" : "-light"));
        ui::release(w, {1, 1});
        ui::moveTo(w, all[2]->frameInWindow().center());
        ui::advance(1500);
        picture(w, std::string("states-hover") + (dark ? "-dark" : "-light"));
    }
}
