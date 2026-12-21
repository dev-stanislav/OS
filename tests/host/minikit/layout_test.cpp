#include "kit.h"

static void place(View& v, Size s) { renderView(v, s); }

TEST(stack_grow_and_justify)
{
    ui::begin();
    HStack row(10, Insets(5));
    auto* a = row.add<Probe>(Size{40, 20});
    auto* b = row.add<Probe>(Size{40, 30});
    auto* c = row.add<Probe>(Size{40, 10});
    b->layout.grow = 1;
    EQUAL(row.measured({1000, 1000}).w, 150.0f);
    EQUAL(row.measured({1000, 1000}).h, 40.0f);
    place(row, {250, 50});
    EQUAL(a->frame().x, 5.0f);
    EQUAL(a->frame().y, 15.0f);                     // centred across
    EQUAL(b->frame().w, 140.0f);
    EQUAL(c->frame().x, 205.0f);
    b->layout.grow = 0;
    row.justify = Align::End;
    row.relayout();
    place(row, {250, 50});
    EQUAL(c->frame().right(), 245.0f);
    row.justify = Align::Center;
    row.relayout();
    place(row, {250, 50});
    EQUAL(a->frame().x, 55.0f);
}

TEST(stack_shrink_margins_limits)
{
    ui::begin();
    HStack row(0);
    auto* a = row.add<Probe>(Size{100, 20});
    auto* b = row.add<Probe>(Size{100, 20});
    a->layout.shrink = 1;
    a->layout.minWidth = 30;
    b->layout.margin = Insets(5);
    place(row, {150, 40});
    EQUAL(a->frame().w, 40.0f);
    EQUAL(b->frame().x, 45.0f);
    EQUAL(b->frame().w, 100.0f);
    place(row, {100, 40});
    EQUAL(a->frame().w, 30.0f);                     // not below the minimum
    a->setVisible(false);
    place(row, {150, 40});
    EQUAL(b->frame().x, 5.0f);                      // hidden views take no space
    VStack column(4);
    auto* wide = column.add<Probe>(Size{50, 10});
    wide->layout.maxWidth = 80;
    auto* fixed = column.add<Probe>(Size{50, 10});
    fixed->layout.width = 33;
    fixed->layout.align = Align::End;
    fixed->layout.alignSet = true;
    place(column, {200, 100});
    EQUAL(wide->frame().w, 80.0f);
    EQUAL(fixed->frame().right(), 200.0f);
    EQUAL(fixed->frame().w, 33.0f);
}

TEST(grid_flow_zstack)
{
    ui::begin();
    Grid grid(3, 10);
    std::vector<Probe*> cells;
    for (int i = 0; i < 5; i++) cells.push_back(grid.add<Probe>(Size{20, 10.0f * static_cast<float>(i + 1)}));
    place(grid, {320, 200});
    EQUAL(cells[0]->frame().w, 100.0f);
    EQUAL(cells[1]->frame().x, 110.0f);
    EQUAL(cells[3]->frame().y, 40.0f);              // the first row is 30 high
    Flow flow(10);
    std::vector<Probe*> words;
    for (int i = 0; i < 4; i++) words.push_back(flow.add<Probe>(Size{40, 10}));
    EQUAL(flow.measured({100, 1000}).h, 30.0f);
    place(flow, {100, 100});
    EQUAL(words[2]->frame().y, 20.0f);
    EQUAL(words[2]->frame().x, 0.0f);
    ZStack z;
    auto* mid = z.add<Probe>(Size{20, 10});
    mid->layout.align = Align::Center;
    mid->layout.alignSet = true;
    place(z, {100, 50});
    EQUAL(mid->frame().x, 40.0f);
    EQUAL(mid->frame().y, 20.0f);
}

TEST(pixel_alignment)
{
    for (float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        ui::begin({.scale = scale});
        HStack row(7.3f);
        for (int i = 0; i < 9; i++) row.add<Probe>(Size{13.7f, 9.1f});
        renderView(row, {400, 41}, scale);
        for (const auto& c : row.children()) {
            Rect f = c->frame();
            for (float edge : {f.x, f.y, f.right(), f.bottom()}) {
                float px = edge * scale;
                CHECK(std::fabs(px - std::floor(px + 0.5f)) < 0.01f);
            }
        }
    }
    ui::begin();
}

TEST(relayout_is_cached_and_fast)
{
    ui::begin();
    auto* w = window({800, 1200});
    auto* all = w->setContent<VStack>(2.0f);
    std::vector<Probe*> leaves;
    for (int i = 0; i < 40; i++) {
        auto* row = all->add<HStack>(4.0f);
        for (int k = 0; k < 10; k++) leaves.push_back(row->add<Probe>(Size{30, 16}));
    }
    w->show();
    ui::advance(0);
    int before = 0, after = 0;
    for (Probe* p : leaves) before += p->measures;
    const int rounds = 200;
    double start = milliseconds();
    for (int i = 0; i < rounds; i++) {
        leaves[155]->size.w = 30 + static_cast<float>(i % 7);
        leaves[155]->relayout();
        w->d->layout();
    }
    double each = (milliseconds() - start) / rounds;
    for (Probe* p : leaves) after += p->measures;
    printf("    relayout of 451 views with one change: %.3f ms (with sanitizers)\n", each);
    CHECK(each < 1.0);
    // Only the changed row is measured again (its ten views get new proposals),
    // not the other 390.
    CHECK(after - before <= rounds * 10 * 4);
}

TEST(scroll_view)
{
    ui::begin();
    auto* w = window({200, 100});
    auto* s = w->setContent<ScrollView>();
    auto* column = s->setContent<VStack>(0.0f);
    std::vector<Probe*> rows;
    for (int i = 0; i < 20; i++) rows.push_back(column->add<Probe>(Size{50, 20}, true));
    w->show();
    ui::advance(0);
    EQUAL(column->frame().w, 200.0f);
    ui::wheel(w, {50, 50}, 2);
    ui::advance(500);
    EQUAL(s->offset().y, 2 * s->scrollStep);
    ui::wheel(w, {50, 50}, 1000);
    ui::advance(500);
    EQUAL(s->offset().y, 300.0f);
    s->scrollTo({0, -50});
    EQUAL(s->offset().y, 0.0f);
    // Keyboard focus scrolls into view.
    rows[12]->focus();
    ui::advance(500);
    Rect f = rows[12]->frameInWindow();
    CHECK(f.y >= 0 && f.bottom() <= 100);
    // Shrinking the content moves the offset back.
    s->scrollTo({0, 300});
    while (column->children().size() > 6) column->remove(column->children().back().get());
    ui::advance(0);
    EQUAL(s->offset().y, 20.0f);
    // Dragging the bar.
    s->scrollTo({0, 0});
    ui::advance(0);
    ui::moveTo(w, {195, 10});
    ui::drag(w, {195, 10}, {195, 100});
    EQUAL(s->offset().y, 20.0f);
}

TEST(split_view)
{
    ui::begin();
    auto* w = window({600, 100});
    auto* s = w->setContent<SplitView>(Axis::Horizontal, 200.0f);
    auto* a = s->add<Probe>();
    auto* b = s->add<Probe>();
    float told = 0;
    s->onResize = [&](float v) { told = v; };
    w->show();
    ui::advance(0);
    EQUAL(a->frame().w, 200.0f);
    ui::drag(w, {200, 50}, {300, 50});
    CHECK(std::fabs(a->frame().w - 300) <= 1);
    EQUAL(told, s->firstSize);
    ui::drag(w, {s->firstSize, 50}, {10, 50});
    EQUAL(a->frame().w, s->minFirst);
    ui::drag(w, {s->firstSize, 50}, {600, 50});
    CHECK(b->frame().w >= s->minSecond);
    s->collapsed = true;
    s->relayout();
    ui::advance(0);
    EQUAL(b->frame().w, 600.0f);
}

TEST(tab_bar)
{
    ui::begin();
    auto* w = window({600, 36});
    auto* t = w->setContent<TabBar>();
    int one = t->addTab("one"), two = t->addTab("two"), three = t->addTab("three");
    int chosen = 0, closed = 0, added = 0, moved = 0;
    t->onSelect = [&](int id) { chosen = id; };
    t->onClose = [&](int id) { closed = id; };
    t->onAdd = [&] { added++; };
    t->onReorder = [&] { moved++; };
    t->select(one);
    w->show();
    ui::advance(0);
    ui::click(w, {300, 18});
    EQUAL(chosen, two);
    EQUAL(t->selected(), two);
    ui::click(w, {300, 18}, 3);                 // middle button closes
    EQUAL(closed, two);
    ui::click(w, {588, 18});
    EQUAL(added, 1);
    ui::drag(w, {100, 18}, {560, 18});
    CHECK(moved > 0);
    EQUAL(t->tabs().back().id, one);
    t->removeTab(three);
    t->removeTab(one);
    t->removeTab(two);
    ui::advance(300);
    EQUAL(t->tabs().size(), 0u);
}

TEST(zero_sizes)
{
    ui::begin({.scale = 1.25f});
    auto* w = window({300, 200}, WindowStyle::Standard);
    auto* all = w->setContent<VStack>();
    all->add<Label>("A label that wraps")->wrap = true;
    all->add<ScrollView>()->setContent<Probe>();
    all->add<Separator>();
    all->add<TextField>("text");
    w->show();
    for (Size s : {Size{0, 0}, Size{1, 1}, Size{0, 200}, Size{5000, 1}, Size{300, 200}}) {
        w->d->setSize(s);
        ui::advance(0);
        w->snapshot();
        ui::click(w, {0, 0});
        if (allWindows().empty()) break;        // the close button may be there
    }
    VStack empty;
    renderView(empty, {0, 0});                  // must not crash
}
