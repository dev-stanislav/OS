// Lists, tables, icon views: selection, keyboard, drag and drop, speed.
#include "ui.h"

static std::string chosen(const Collection* c)
{
    std::string s;
    for (int i : c->selected()) s += (s.empty() ? "" : ",") + std::to_string(i);
    return s;
}
static Point centre(const Collection* c, int item)
{
    Rect r = c->itemRect(item), f = c->frameInWindow();
    return {f.x + r.x + std::min(60.0f, r.w / 2), f.y + r.y + r.h / 2};
}
static ListView* fruit(Size size = {300, 240})
{
    auto* l = show<ListView>(size);
    l->selectionMode = Selection::Multiple;
    l->setItems({{.title = "Apple"}, {.title = "Apricot"}, {.title = "Banana"}, {.title = "Cherry", .enabled = false},
                 {.title = "Damson"}, {.title = "Elderberry"}});
    ui::advance(0);
    return l;
}

TEST(list_mouse)
{
    ui::begin();
    auto* l = fruit();
    auto* w = l->window();
    int selects = 0, activated = -1;
    l->onSelect = [&] { selects++; };
    l->onActivate = [&](int i) { activated = i; };
    ui::click(w, centre(l, 1));
    EQUAL(chosen(l), "1");
    ui::click(w, centre(l, 4), 1, 1, {.shift = true});
    EQUAL(chosen(l), "1,2,3,4");
    ui::click(w, centre(l, 2), 1, 1, {.ctrl = true});
    EQUAL(chosen(l), "1,3,4");
    ui::click(w, centre(l, 0));
    EQUAL(chosen(l), "0");
    EQUAL(selects, 4);
    ui::click(w, centre(l, 3));             // disabled
    EQUAL(chosen(l), "0");
    ui::click(w, centre(l, 5), 1, 2);
    EQUAL(activated, 5);
    l->setSelection({1, 2, 99});
    EQUAL(chosen(l), "1,2");
    ui::click(w, centre(l, 2));             // one of several, on release
    EQUAL(chosen(l), "2");
}
TEST(list_keyboard)
{
    ui::begin();
    auto* l = fruit();
    int activated = -1;
    l->onActivate = [&](int i) { activated = i; };
    l->focus();
    ui::key("Down");
    EQUAL(chosen(l), "0");
    ui::key("End");
    EQUAL(chosen(l), "5");
    ui::key("Up");
    ui::key("Up");                          // over the disabled one
    EQUAL(chosen(l), "2");
    ui::key("Shift+Home");
    EQUAL(chosen(l), "0,1,2");
    ui::key("Enter");
    EQUAL(activated, 0);
    ui::key("Ctrl+Down");
    ui::key("Ctrl+Down");
    ui::key("Ctrl+Space");
    EQUAL(chosen(l), "0,1");
    ui::advance(2000);
    ui::type("ap");
    EQUAL(l->current(), 0);
    ui::type("r");
    EQUAL(l->current(), 1);
    ui::advance(2000);
    ui::type("a");
    EQUAL(l->current(), 0);                 // the next one with this letter
    ui::type("a");
    EQUAL(l->current(), 1);
    ui::key("Ctrl+A");
    EQUAL(chosen(l), "0,1,2,4,5");
    // The data shrinks under the selection.
    l->setItems({{.title = "Only"}});
    EQUAL(chosen(l), "0");
    l->setItems({});
    EQUAL(chosen(l), "");
    ui::key("Down");
    ui::key("PageDown");
    ui::key("Enter");
    l->window()->snapshot();
}
TEST(list_menu)
{
    ui::begin();
    auto* l = fruit();
    int menuFor = -5;
    l->itemMenu = [&](int i) {
        menuFor = i;
        return Menu({MenuItem("Open", [] {})});
    };
    ui::click(l->window(), centre(l, 2), 2);
    EQUAL(menuFor, 2);
    EQUAL(chosen(l), "2");
    EQUAL(ui::popups().size(), 1u);
    ui::key("Escape");
    ui::advance(300);
    Rect f = l->frameInWindow();
    ui::click(l->window(), {f.x + 50, f.bottom() - 5}, 2);
    EQUAL(menuFor, -1);
    ui::key("Escape");
}
TEST(list_editing)
{
    ui::begin();
    auto* l = fruit();
    std::string result;
    int answers = 0, ok = -1;
    auto done = [&](bool accepted, const std::string& s) { answers++; ok = accepted; result = s; };
    l->focus();
    l->select(1);
    l->editItem(1, "Apricot.txt", true, done);
    CHECK(l->editing());
    ui::advance(0);
    picture(l->window(), "list-editing");
    ui::type("Plum");
    ui::key("Enter");
    EQUAL(answers, 1);
    EQUAL(ok, 1);
    EQUAL(result, "Plum.txt");
    CHECK(l->focused() && !l->editing());
    l->editItem(2, "Banana", false, done);
    ui::type("x");
    ui::key("Escape");
    EQUAL(answers, 2);
    EQUAL(ok, 0);
    l->editItem(2, "Banana", false, done);
    ui::type("Pear");
    ui::click(l->window(), centre(l, 4));   // a click elsewhere accepts
    EQUAL(answers, 3);
    EQUAL(ok, 1);
    EQUAL(result, "Pear");
}
TEST(list_drag_and_drop)
{
    ui::begin();
    auto* l = fruit();
    std::set<int> dragged;
    int target = -5, finished = -1;
    std::string got;
    l->dragData = [&](const std::set<int>& items) { dragged = items; return DataBundle::text("fruit"); };
    l->onDragged = [&](int action) { finished = action; };
    l->canDrop = [](int item, const DragEvent&) { return item == 4 ? static_cast<int>(DropMove) : 0; };
    l->onDrop = [&](int item, const DragEvent& e) {
        target = item;
        if (const std::string* s = e.data->get("text/plain")) got = *s;
        return static_cast<int>(DropMove);
    };
    l->setSelection({0, 1});
    ui::drag(l->window(), centre(l, 1), centre(l, 4));
    EQUAL(dragged.size(), 2u);
    EQUAL(finished, static_cast<int>(DropNone));    // needs a server to go on
    EQUAL(ui::dropOn(l->window(), centre(l, 4), DataBundle::text("fruit")), static_cast<int>(DropMove));
    EQUAL(target, 4);
    EQUAL(got, "fruit");
    EQUAL(chosen(l), "0,1");
    target = -5;
    EQUAL(ui::dropOn(l->window(), centre(l, 0), DataBundle::text("x")), 0);
    EQUAL(target, -5);
}

// Only what is seen is asked for, and scrolling does not get slower with size.
TEST(table_virtual)
{
    ui::begin();
    auto* t = show<TableView>({700, 500});
    int asked = 0, lowest = 1 << 30, highest = -1;
    t->setColumns({{.title = "Name", .grow = true}, {.title = "Size", .width = 90}, {.title = "Kind", .width = 90}});
    t->count = [] { return 100000; };
    t->text = [&](int row, int column) {
        asked++;
        lowest = std::min(lowest, row);
        highest = std::max(highest, row);
        return base::format("Cell %d %d", row, column);
    };
    t->reload();
    double worst = 0, sum = 0;
    const int frames = 100;
    Rect f = t->frameInWindow();
    for (int i = 0; i < frames; i++) {
        asked = 0;
        double start = milliseconds();
        ui::wheel(t->window(), f.center(), i % 3 ? 300 : 7);
        t->window()->snapshot();
        double d = milliseconds() - start;
        worst = std::max(worst, d);
        sum += d;
        CHECK(asked <= 3 * 20);
    }
    printf("    100000 rows, 3 columns, 700x500: %.1f ms for a scrolled picture, worst %.1f ms\n", sum / frames, worst);
    t->focus();
    ui::key("End");
    lowest = 1 << 30;
    t->window()->snapshot();
    EQUAL(t->current(), 99999);
    EQUAL(highest, 99999);
    CHECK(lowest > 99970);
    Rect last = t->itemRect(99999);
    CHECK(last.bottom() <= t->bounds().h && last.y > 0);
    ui::key("PageUp");
    CHECK(t->current() < 99999 && t->current() > 99960);
    ui::key("Home");
    EQUAL(t->current(), 0);
    double start = milliseconds();
    t->selectionMode = Selection::Multiple;
    ui::key("Ctrl+A");
    printf("    all selected in %.1f ms\n", milliseconds() - start);
    EQUAL(t->selected().size(), 100000u);
}
TEST(list_virtual)
{
    ui::begin();
    auto* l = show<ListView>({300, 400});
    int drawn = 0;
    l->rowHeight = 30;
    l->count = [] { return 1000000; };
    l->drawRow = [&](Painter& p, int i, Rect r, bool, bool) {
        drawn++;
        p.text(std::to_string(i), r, theme().body, theme().text);
    };
    l->reload();
    l->scrollToItem(777777);
    drawn = 0;
    l->window()->snapshot();
    CHECK(drawn > 5 && drawn < 20);
    // Positions stay exact far down.
    for (int i : {777770, 777777}) {
        Rect r = l->itemRect(i);
        EQUAL(r.h, 30.0f);
        EQUAL(l->itemAt({50, r.center().y}), i);
    }
}
TEST(table_header)
{
    ui::begin();
    auto* t = show<TableView>({500, 300});
    t->setColumns({{.title = "Name", .width = 200}, {.title = "Size", .width = 100}, {.title = "Fixed", .width = 80, .sortable = false}});
    t->count = [] { return 5; };
    t->text = [](int row, int column) { return column ? std::to_string(row) : std::string("A rather long name of a file in this row") + std::to_string(row); };
    int sorted = -1, calls = 0;
    bool up = false;
    t->onSort = [&](int c, bool ascending) { sorted = c; up = ascending; calls++; };
    t->reload();
    Rect f = t->frameInWindow();
    auto header = [&](float x) { return Point{f.x + x, f.y + 12}; };
    ui::click(t->window(), header(250));
    CHECK(sorted == 1 && up);
    ui::click(t->window(), header(250));
    CHECK(sorted == 1 && !up);
    ui::click(t->window(), header(340));
    EQUAL(calls, 2);
    ui::drag(t->window(), header(204), header(264));
    ui::click(t->window(), header(255));    // now inside the first column
    EQUAL(sorted, 0);
    ui::advance(1000);
    ui::click(t->window(), header(264), 1, 2);      // as wide as the text needs
    ui::advance(1000);
    ui::click(t->window(), header(100));
    CHECK(sorted == 0 && !up);
    t->setSort(1, true);
    EQUAL(t->sortColumn(), 1);
    picture(t->window(), "table-header");
    // Narrower than its columns: scrolls sideways.
    ui::wheel(t->window(), f.center(), 0, 3);
    t->window()->snapshot();
}
TEST(tree_keys)
{
    ui::begin();
    auto* t = show<TableView>({400, 300});
    std::vector<int> open(3, 0);
    // Three folders with two files each.
    struct Row { int folder, file; };
    std::vector<Row> rows;
    auto rebuild = [&] {
        rows.clear();
        for (int i = 0; i < 3; i++) {
            rows.push_back({i, -1});
            for (int k = 0; k < 2 && open[static_cast<size_t>(i)]; k++) rows.push_back({i, k});
        }
        t->reload();
    };
    t->setColumns({{.title = "Name", .grow = true}});
    t->count = [&] { return static_cast<int>(rows.size()); };
    t->text = [&](int i, int) { return std::to_string(rows[static_cast<size_t>(i)].folder); };
    t->level = [&](int i) { return rows[static_cast<size_t>(i)].file < 0 ? 0 : 1; };
    t->expandable = [&](int i) { Row r = rows[static_cast<size_t>(i)]; return r.file >= 0 ? 0 : open[static_cast<size_t>(r.folder)] ? 2 : 1; };
    t->onToggle = [&](int i) {
        int& o = open[static_cast<size_t>(rows[static_cast<size_t>(i)].folder)];
        o = !o;
        rebuild();
    };
    rebuild();
    ui::advance(0);
    t->focus();
    ui::key("Down");
    ui::key("Down");
    ui::key("Right");
    EQUAL(rows.size(), 5u);
    ui::key("Right");
    EQUAL(t->current(), 2);
    ui::key("Down");
    ui::key("Left");
    EQUAL(t->current(), 1);
    ui::key("Left");
    EQUAL(rows.size(), 3u);
    Rect r = t->itemRect(2), f = t->frameInWindow();
    ui::click(t->window(), {f.x + r.x + 12, f.y + r.center().y});
    EQUAL(rows.size(), 5u);
    EQUAL(t->current(), 1);                 // the triangle does not select
}
TEST(grid_input)
{
    ui::begin();
    auto* g = show<GridView>({470, 420});       // four columns
    g->selectionMode = Selection::Multiple;
    g->count = [] { return 10; };
    g->item = [](int i) { return GridView::Item{.title = "Item " + std::to_string(i)}; };
    g->reload();
    ui::advance(0);
    g->focus();
    ui::key("Right");
    EQUAL(g->current(), 0);
    ui::key("Right");
    ui::key("Down");
    EQUAL(g->current(), 5);
    ui::key("Down");
    EQUAL(g->current(), 9);
    ui::key("Up");
    ui::key("Right");
    ui::key("Right");
    EQUAL(g->current(), 7);
    ui::key("Down");                        // the row below is shorter
    EQUAL(g->current(), 9);
    // Rubber band over the first two of both rows.
    Rect f = g->frameInWindow(), b = g->itemRect(5);
    ui::drag(g->window(), {f.x + 3, f.y + 3}, {f.x + b.center().x + 10, f.y + b.center().y});
    EQUAL(chosen(g), "0,1,4,5");
    ui::click(g->window(), {f.x + 3, f.y + 3});
    EQUAL(chosen(g), "");
    EQUAL(g->itemAt({b.x + 1, b.y + 5}), -1);
    EQUAL(g->itemAt({b.center().x, b.y + 30}), 5);
    ui::press(g->window(), {f.x + 3, f.y + 3});
    ui::moveTo(g->window(), {f.x + b.center().x + 10, f.y + b.center().y});
    ui::advance(100);
    picture(g->window(), "grid-band");
    ui::release(g->window(), {f.x + 5, f.y + 5});
    g->select(5);
    g->editItem(5, "Item 5", false, {});
    ui::advance(100);
    picture(g->window(), "grid-editing");
    ui::key("Escape");
}
TEST(collection_survives_callbacks)
{
    // The application may take the list away, or change it, in any callback.
    ui::begin();
    auto* l = fruit();
    l->onActivate = [l](int) { l->setItems({}); };
    ui::click(l->window(), centre(l, 5), 1, 2);
    ui::advance(100);
    l = fruit();
    l->onSelect = [l] { l->window()->close(); };
    ui::click(l->window(), centre(l, 2));
    ui::advance(500);
}
