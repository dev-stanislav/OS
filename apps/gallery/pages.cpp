#include "pages.h"

#include <cctype>
#include <cmath>

using namespace mk;

namespace {

// A caption with a row of samples below it.
HStack* sample(Stack* page, const char* caption, float spacing = 10)
{
    auto* group = page->add<VStack>(7);
    group->add<Label>(caption, theme().caption, theme().textTertiary);
    auto* row = group->add<HStack>(spacing);
    return row;
}
template <class T>
T* disabled(T* view)
{
    view->setEnabled(false);
    return view;
}
template <class T>
T* sized(T* view, float width, float height = -1)
{
    view->layout.width = width;
    if (height >= 0) view->layout.height = height;
    return view;
}
std::unique_ptr<VStack> newPage(const char* title)
{
    auto page = std::make_unique<VStack>(16, Insets(24, 20));
    page->align = Align::Start;
    page->add<Label>(title, theme().title);
    return page;
}

std::unique_ptr<View> buttons()
{
    auto page = newPage(tr("Buttons"));
    auto* status = new Label(tr("Nothing pressed yet"));
    status->secondary = true;
    auto say = [status](const char* what) { return [=] { status->setText(base::format(tr("Pressed: %s"), what)); }; };

    auto* row = sample(page.get(), tr("Normal, default, destructive, link, flat"));
    row->add<Button>(tr("Open"), say("Open"));
    row->add<Button>(tr("Save"), say("Save"), ButtonStyle::Primary);
    row->add<Button>(tr("Erase"), say("Erase"), ButtonStyle::Danger);
    row->add<Button>(tr("Learn more"), say("Learn more"), ButtonStyle::Link);
    row->add<Button>(tr("Later"), say("Later"), ButtonStyle::Plain);

    row = sample(page.get(), tr("Disabled"));
    disabled(row->add<Button>(tr("Open")));
    disabled(row->add<Button>(tr("Save"), nullptr, ButtonStyle::Primary));
    disabled(row->add<Button>(tr("Erase"), nullptr, ButtonStyle::Danger));
    disabled(row->add<Button>(tr("Learn more"), nullptr, ButtonStyle::Link));
    disabled(row->add<Button>(tr("Later"), nullptr, ButtonStyle::Plain));

    row = sample(page.get(), tr("With a symbol, small"));
    row->add<Button>(tr("Add"), say("Add"))->setIcon("symbols/plus");
    row->add<Button>(tr("Download"), say("Download"), ButtonStyle::Primary)->setIcon("symbols/download");
    row->add<Button>(tr("Small"), say("Small"))->small = true;
    auto* small = row->add<Button>(tr("Add"), say("small Add"));
    small->small = true;
    small->iconSize = 12;
    small->setIcon("symbols/plus");

    row = sample(page.get(), tr("Tool buttons: normal, on, disabled"), 4);
    row->add<Button>("symbols/copy", tr("Copy"), say("Copy"));
    row->add<Button>("symbols/paste", tr("Paste"), say("Paste"));
    auto* bold = row->add<Button>("symbols/bold", tr("Bold"), nullptr);
    bold->toggled = true;
    bold->onClick = [bold] {
        bold->toggled = !bold->toggled;
        bold->invalidate();
    };
    disabled(row->add<Button>("symbols/trash", tr("Delete"), nullptr));
    page->addView(std::unique_ptr<View>(status));
    return page;
}

std::unique_ptr<View> choices()
{
    auto page = newPage(tr("Choices"));
    auto* row = sample(page.get(), tr("Check box: off, on, mixed, disabled"), 18);
    row->add<Checkbox>(tr("Grid"));
    row->add<Checkbox>(tr("Rulers"), true);
    row->add<Checkbox>(tr("Some of them"))->mixed = true;
    disabled(row->add<Checkbox>(tr("Locked")));
    disabled(row->add<Checkbox>(tr("Locked"), true));

    row = sample(page.get(), tr("Radio buttons"), 40);
    row->align = Align::Start;
    row->add<RadioGroup>(std::vector<std::string>{tr("Small"), tr("Medium"), tr("Large")}, 1);
    disabled(row->add<RadioGroup>(std::vector<std::string>{tr("Left"), tr("Right")}, 0));

    row = sample(page.get(), tr("Switch: off, on, disabled"));
    row->add<Switch>();
    row->add<Switch>(true);
    disabled(row->add<Switch>());
    disabled(row->add<Switch>(true));

    row = sample(page.get(), tr("Segmented control"));
    using Segments = std::vector<SegmentedControl::Segment>;
    row->add<SegmentedControl>(Segments{{tr("Day"), {}, ""}, {tr("Week"), {}, ""}, {tr("Month"), {}, ""}});
    row->add<SegmentedControl>(Segments{{"", "symbols/view-icons", tr("Icons")}, {"", "symbols/view-list", tr("List")},
                                        {"", "symbols/view-columns", tr("Columns")}}, 1);
    disabled(row->add<SegmentedControl>(Segments{{tr("On"), {}, ""}, {tr("Off"), {}, ""}}));

    row = sample(page.get(), tr("Pop-up button"));
    std::vector<std::string> order{tr("By name"), tr("By date"), tr("By size"), tr("By kind")};
    row->add<ComboBox>(order);
    disabled(row->add<ComboBox>(order, 1));

    auto* card = page->add<Card>(tr("In a group"), tr("Settings are saved at once."));
    card->layout.width = 420;
    card->row<Switch>(tr("Show hidden files"), true);
    card->row<ComboBox>(tr("Open folders in"), std::vector<std::string>{tr("The same window"), tr("A new tab")});
    card->row<Slider>(tr("Icon size"), 32, 128, 64);
    return page;
}

std::unique_ptr<View> values()
{
    auto page = newPage(tr("Values"));
    auto* row = sample(page.get(), tr("Slider: continuous, five steps, with symbols, disabled"), 18);
    auto* number = new Label("40");
    sized(row->add<Slider>(0, 100, 40, [number](double v) { number->setText(std::to_string(static_cast<int>(v))); }), 120);
    sized(number, 26);
    row->addView(std::unique_ptr<View>(number));
    auto* steps = sized(row->add<Slider>(0, 4, 2), 120);
    steps->step = 1;
    steps->ticks = 5;
    auto* volume = sized(row->add<Slider>(0, 100, 64), 170);
    volume->minIcon = "symbols/volume-1";
    volume->maxIcon = "symbols/volume-3";
    disabled(sized(row->add<Slider>(0, 100, 30), 90));

    row = sample(page.get(), tr("Stepper, disabled"));
    row->add<Stepper>(0, 100, 12);
    disabled(row->add<Stepper>(1, 9, 3));

    row = sample(page.get(), tr("Progress: empty, half, full, unknown length; spinner"));
    for (double v : {0.0, 0.5, 1.0, -1.0}) sized(row->add<ProgressBar>(v), 110);
    row->add<Spinner>();
    row->add<Spinner>(32);

    row = sample(page.get(), tr("Colour, disabled"));
    row->add<ColorWell>(theme().accent);
    row->add<ColorWell>(gfx_with_alpha(theme().danger, 0.5f));
    disabled(row->add<ColorWell>(theme().success));

    row = sample(page.get(), tr("Graph"));
    auto* graph = sized(row->add<GraphView>(90), 420, 110);
    graph->format = [](double v) { return base::format("%.0f %%", v); };
    int cpu = graph->addSeries(tr("Processor"), theme().accentText), disk = graph->addSeries(tr("Disk"), theme().warning, false);
    for (int i = 0; i < 90; i++) {
        double x = i * 0.12;
        graph->push(cpu, 34 + 18 * std::sin(x) + 9 * std::sin(3.1 * x));
        graph->push(disk, 14 + 11 * std::sin(0.7 * x + 2));
    }
    return page;
}

std::unique_ptr<View> texts()
{
    auto page = newPage(tr("Text"));
    auto* row = sample(page.get(), tr("Text field: empty, filled, wrong, disabled"));
    row->align = Align::Start;
    sized(row->add<TextField>("", tr("Name")), 130)->name = "first-field";
    sized(row->add<TextField>("Olena"), 130);
    auto* wrong = sized(row->add<TextField>("a/b"), 150);
    wrong->setError(tr("A slash is not allowed"));
    disabled(sized(row->add<TextField>(tr("Locked")), 110));

    row = sample(page.get(), tr("Password, search, search in a toolbar"));
    auto* password = sized(row->add<TextField>("password", tr("Password")), 150);
    password->secure = true;
    sized(row->add<SearchField>(tr("Search")), 170)->setText("light");
    auto* search = sized(row->add<SearchField>(tr("Search")), 170);
    search->toolbar = true;

    row = sample(page.get(), tr("Label: ellipsis at the end, in the middle, wrapped, selectable"), 20);
    row->align = Align::Start;
    std::string path = "/Users/olena/Documents/Reports/2026/Quarterly summary.txt";
    sized(row->add<Label>(path), 130);
    sized(row->add<Label>(path), 130)->middleEllipsis = true;
    auto* wrapped = sized(row->add<Label>(""), 180);
    wrapped->setText(tr("The kernel wakes the window server, and the window server wakes the desktop."));
    wrapped->wrap = true;
    row->add<Label>("192.168.1.24", theme().mono)->selectable = true;

    row = sample(page.get(), tr("Text area"));
    auto* frame = sized(row->add<VStack>(0, 1), 560, 122);
    frame->background = theme().separatorStrong;
    auto* area = frame->add<TextView>();
    area->layout.grow = 1;
    area->placeholder = tr("Write something");
    area->setText("Light at the horizon.\n\nText wraps at the edge of the view, keeps its place when the window is "
                  "resized, and knows \xD1\x83\xD0\xBA\xD1\x80\xD0\xB0\xD1\x97\xD0\xBD\xD1\x81\xD1\x8C\xD0\xBA\xD1\x83, "
                  "fran\xC3\xA7" "ais and e\xCC\x81 made of two characters.");
    return page;
}

std::unique_ptr<View> lists()
{
    auto page = newPage(tr("Lists"));
    auto* row = page->add<HStack>(16);
    row->align = Align::Stretch;
    auto frame = [&](float w) {
        auto* box = row->add<VStack>(0, 1);
        box->background = theme().separator;
        box->radius = 1;
        box->layout.width = w;
        box->layout.height = 330;
        return box;
    };
    auto* files = frame(230)->add<ListView>();
    files->layout.grow = 1;
    files->selectionMode = Selection::Multiple;
    files->name = "files";
    std::vector<ListItem> items;
    const char* names[] = {"Roadmap.txt", "Changelog.txt", "Architecture.txt", "Licence.txt", "Photos", "main.c", "Archive.zip"};
    const char* icons[] = {"files/text", "files/text", "files/text", "files/text", "files/folder", "files/code", "files/archive"};
    for (int i = 0; i < 7; i++)
        items.push_back({.title = names[i], .detail = base::format("%d KB", 18 + i * 7), .icon = icons[i], .enabled = i != 3});
    files->setItems(items);
    files->setSelection({2});
    files->dragData = [names](const std::set<int>& chosen) {
        std::string all;
        for (int i : chosen) all += std::string(all.empty() ? "" : "\n") + names[i];
        return DataBundle::text(all);
    };

    auto* people = frame(200)->add<ListView>();
    people->layout.grow = 1;
    people->separators = true;
    people->iconSize = 28;
    people->setItems({{.title = "Olena Kovalenko", .subtitle = tr("Administrator"), .icon = "symbols/user", .badge = "3"},
                      {.title = "Taras", .subtitle = tr("Standard account"), .icon = "symbols/user"},
                      {.title = tr("Guest"), .subtitle = tr("Files are erased at logout"), .icon = "symbols/user"}});

    auto* side = frame(170)->add<VStack>();
    side->background = theme().sidebar;
    side->layout.grow = 1;
    auto* places = side->add<ListView>();
    places->sidebar = true;
    places->layout.grow = 1;
    places->setItems({{.title = tr("Favourites"), .header = true},
                      {.title = tr("Home"), .icon = "symbols/home"},
                      {.title = tr("Documents"), .icon = "symbols/documents", .badge = "12"},
                      {.title = tr("Downloads"), .icon = "symbols/download"},
                      {.title = tr("Volumes"), .header = true},
                      {.title = "MiniOS", .icon = "symbols/disk"},
                      {.title = tr("Not connected"), .icon = "symbols/server", .enabled = false}});
    places->select(1);
    return page;
}

// 100000 made up rows, computed when they are drawn.
std::unique_ptr<View> table()
{
    auto page = std::make_unique<VStack>();
    auto* table = page->add<TableView>();
    table->name = "table";
    table->layout.grow = 1;
    table->selectionMode = Selection::Multiple;
    table->setColumns({{.title = tr("Name"), .width = 220, .grow = true},
                       {.title = tr("Number"), .width = 90, .align = TextAlign::Right},
                       {.title = tr("Square"), .width = 130, .align = TextAlign::Right},
                       {.title = tr("Even"), .width = 80, .sortable = false}});
    auto down = std::make_shared<bool>(false);
    auto number = [down](int row) { return *down ? 99999 - row : row; };
    table->count = [] { return 100000; };
    table->text = [number](int row, int column) -> std::string {
        long long n = number(row);
        switch (column) {
        case 0: return base::format("Row %lld", n);
        case 1: return std::to_string(n);
        case 2: return std::to_string(n * n);
        default: return n % 2 ? tr("No") : tr("Yes");
        }
    };
    table->icon = [](int, int column) { return column == 0 ? Icon("symbols/file") : Icon(); };
    table->onSort = [table, down](int, bool ascending) {        // all columns grow together
        *down = !ascending;
        table->reload();
    };
    table->setSort(0, true);
    table->reload();
    table->select(3);
    return page;
}

struct Node {
    std::string name;
    std::vector<Node> children;
    bool open = false;
};
std::unique_ptr<View> tree()
{
    auto page = std::make_unique<VStack>();
    auto root = std::make_shared<std::vector<Node>>(std::vector<Node>{
        {"kernel", {{"core", {{"main.c", {}}, {"sched.c", {}}, {"syscall.c", {}}}, true},
                    {"mm", {{"page.c", {}}, {"slab.c", {}}}},
                    {"fs", {{"vfs.c", {}}, {"mnfs", {{"journal.c", {}}}}}}}, true},
        {"lib", {{"c", {{"stdio", {}}, {"string", {}}}}, {"gfx", {{"canvas.c", {}}, {"text.c", {}}}}}},
        {"README.md", {}}});
    struct Row {
        Node* node;
        int level;
    };
    auto rows = std::make_shared<std::vector<Row>>();
    auto flatten = [root, rows] {
        rows->clear();
        std::function<void(std::vector<Node>&, int)> walk = [&](std::vector<Node>& nodes, int level) {
            for (Node& n : nodes) {
                rows->push_back({&n, level});
                if (n.open) walk(n.children, level + 1);
            }
        };
        walk(*root, 0);
    };
    flatten();
    auto row = [rows](int i) { return (*rows)[static_cast<size_t>(i)]; };
    auto* table = page->add<TableView>();
    table->name = "tree";
    table->layout.grow = 1;
    table->setColumns({{.title = tr("Name"), .width = 260, .sortable = false, .grow = true},
                       {.title = tr("Items"), .width = 80, .align = TextAlign::Right, .sortable = false}});
    table->count = [rows] { return static_cast<int>(rows->size()); };
    table->text = [row](int i, int column) {
        size_t n = row(i).node->children.size();
        return column == 0 ? row(i).node->name : n ? std::to_string(n) : std::string("\xE2\x80\x94");
    };
    table->icon = [row](int i, int column) {
        return column ? Icon() : row(i).node->children.empty() ? Icon("files/code") : Icon("files/folder");
    };
    table->level = [row](int i) { return row(i).level; };
    table->expandable = [row](int i) { return row(i).node->children.empty() ? 0 : row(i).node->open ? 2 : 1; };
    table->onToggle = [row, flatten, table](int i) {
        row(i).node->open = !row(i).node->open;
        flatten();
        table->reload();
    };
    table->alternate = false;
    table->reload();
    table->select(1);
    return page;
}

std::unique_ptr<View> icons()
{
    auto page = std::make_unique<VStack>();
    auto* grid = page->add<GridView>();
    grid->name = "grid";
    grid->layout.grow = 1;
    grid->selectionMode = Selection::Multiple;
    static const char* const names[] = {"Documents", "Downloads", "Music", "Pictures", "Roadmap.txt", "main.c",
                                        "Holiday in the mountains 2026.jpg", "Backup.zip", "A very long name without an end.txt",
                                        "Song.mp3", "Film.mp4", "disk.img", ".config", "report.pdf"};
    static const char* const icons[] = {"files/folder-documents", "files/folder-downloads", "files/folder-music",
                                        "files/folder-pictures", "files/text", "files/code", "files/image", "files/archive",
                                        "files/text", "files/audio", "files/video", "files/disk-image", "files/folder",
                                        "files/document"};
    constexpr int kinds = sizeof(names) / sizeof(names[0]);
    grid->count = [] { return 10 * kinds; };
    grid->item = [](int i) {
        GridView::Item item{.title = names[i % kinds], .icon = icons[i % kinds]};
        item.dimmed = item.title[0] == '.';
        return item;
    };
    grid->reload();
    grid->setSelection({1, 6});
    return page;
}

// Words of C in colour; comments of one line.
void highlightC(int, const std::string& s, std::vector<TextView::Span>& out)
{
    const Theme& t = theme();
    static const char* const words[] = {"int", "char", "const", "return", "if", "else", "for", "while", "static", "struct",
                                        "void", "size_t", "sizeof", "unsigned", "long", "break"};
    for (size_t i = 0; i < s.size();) {
        size_t start = i;
        auto letter = [&](size_t k) { return k < s.size() && (isalnum(static_cast<unsigned char>(s[k])) || s[k] == '_'); };
        Color color = 0;
        bool bold = false;
        if (s.compare(i, 2, "//") == 0) {
            i = s.size();
            color = t.textTertiary;
        } else if (s[i] == '#') {
            while (letter(++i)) {}
            color = t.warning;
        } else if (s[i] == '"') {
            for (i++; i < s.size() && s[i] != '"'; i++) i += s[i] == '\\';
            i = std::min(i + 1, s.size());
            color = t.success;
        } else if (letter(i)) {
            while (letter(i)) i++;
            for (const char* w : words)
                if (s.compare(start, i - start, w) == 0) color = t.accentText, bold = true;
            if (isdigit(static_cast<unsigned char>(s[start]))) color = t.danger;
        } else {
            i++;
        }
        if (color) out.push_back({static_cast<int>(start), static_cast<int>(i - start), color, bold});
    }
}
std::unique_ptr<View> editor()
{
    auto page = std::make_unique<VStack>();
    auto* view = page->add<TextView>();
    view->name = "editor";
    view->layout.grow = 1;
    view->font = theme().mono;
    view->lineNumbers = view->highlightLine = true;
    view->highlighter = highlightC;
    view->setText("#include <stdio.h>\n\n// Counts the words of its input.\nint main(void)\n{\n\tint c, inside = 0;\n"
                  "\tunsigned long words = 0;\n\n\twhile ((c = getchar()) != EOF) {\n\t\tint space = c == ' ' || c == '\\n' || "
                  "c == '\\t';\n\t\tif (inside && space) words++;\n\t\tinside = !space;\n\t}\n\tprintf(\"%lu words\\n\", words + "
                  "inside);\n\treturn 0;\n}\n");
    view->select(196, 206);
    return page;
}

std::unique_ptr<View> layout()
{
    auto page = std::make_unique<VStack>(12, 12);
    auto* tabs = page->add<TabBar>();
    tabs->addTab("scheduler.c");
    int second = tabs->addTab("main.c");
    tabs->addTab("Makefile");
    tabs->updateTab(second, "main.c", true);
    tabs->onAdd = [tabs] { tabs->select(tabs->addTab(tr("Untitled"))); };
    tabs->onClose = [tabs](int id) { tabs->removeTab(id); };
    auto* split = page->add<SplitView>(Axis::Horizontal, 200);
    split->layout.grow = 1;
    auto* left = split->add<VStack>(8, 16);
    left->background = theme().sidebar;
    auto* text = left->add<Label>(tr("Drag the line between the two halves."));
    text->wrap = true;
    text->secondary = true;
    split->add<EmptyState>("symbols/search", tr("Nothing found"),
                           tr("No file contains this text. Look for a shorter word, or search in all folders."),
                           tr("Search everywhere"), [] {});
    return page;
}

}  // namespace

const Page kPages[] = {
    {"buttons", "Buttons", "symbols/plus-circle", buttons, true},
    {"choices", "Choices", "symbols/check-circle", choices, true},
    {"values", "Values", "symbols/sliders", values, true},
    {"text", "Text", "symbols/text", texts, true},
    {"lists", "Lists", "symbols/view-list", lists, true},
    {"table", "Table", "symbols/view-columns", table, false},
    {"tree", "Tree", "symbols/branch", tree, false},
    {"icons", "Icons", "symbols/view-icons", icons, false},
    {"editor", "Editor", "symbols/code", editor, false},
    {"layout", "Layout", "symbols/sidebar", layout, false},
};
const int kPageCount = sizeof(kPages) / sizeof(kPages[0]);

std::unique_ptr<View> makeGallery(int page)
{
    auto split = std::make_unique<SplitView>(Axis::Horizontal, 180);
    split->minFirst = 140;
    auto* side = split->add<Stack>(Axis::Vertical, 0.0f);
    side->background = theme().sidebar;
    auto* list = side->add<ListView>();
    list->sidebar = true;
    list->layout.grow = 1;
    list->name = "pages";
    auto* host = split->add<Pages>();
    std::vector<ListItem> items;
    for (int i = 0; i < kPageCount; i++) {
        items.push_back({.title = tr(kPages[i].title), .icon = kPages[i].icon});
        std::unique_ptr<View> view = kPages[i].make();
        if (kPages[i].scrolls) host->add<ScrollView>(std::move(view));
        else host->addView(std::move(view));
    }
    list->setItems(std::move(items));
    list->onSelect = [list, host] {
        if (list->current() >= 0) host->show(list->current());
    };
    list->select(std::clamp(page, 0, kPageCount - 1));
    host->show(std::clamp(page, 0, kPageCount - 1));
    return split;
}
