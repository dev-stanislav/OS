// TextField and TextView with real fonts and synthetic events.
#include <random>

#include "text/rows.h"
#include "ui.h"

using Document = TextDocument;

TEST(rowindex_random)
{
    std::mt19937 rnd(7);
    RowIndex index;
    std::vector<int> model;
    auto rows = [&](int) { return static_cast<int>(1 + rnd() % 5); };
    std::vector<int> fresh;
    auto insert = [&](int line, int count) {
        fresh.clear();
        index.insert(line, count, [&](int) {
            fresh.push_back(rows(0));
            return fresh.back();
        });
        model.insert(model.begin() + line, fresh.begin(), fresh.end());
    };
    insert(0, 3000);
    for (int round = 0; round < 3000; round++) {
        int n = static_cast<int>(model.size()), at = static_cast<int>(rnd() % static_cast<unsigned>(n));
        switch (rnd() % 4) {
        case 0: insert(at, static_cast<int>(rnd() % 40)); break;
        case 1: {
            int count = std::min(n - at, static_cast<int>(rnd() % 45));
            if (count == n) break;
            index.erase(at, count);
            model.erase(model.begin() + at, model.begin() + at + count);
            break;
        }
        default: {
            int value = rows(0);
            index.set(at, value, rnd() % 2);
            model[static_cast<size_t>(at)] = value;
        }
        }
        if (round % 50) continue;
        long long sum = 0;
        for (size_t i = 0; i < model.size(); i++) {
            if (i % 97 == 0) {
                EQUAL(index.before(static_cast<int>(i)), sum);
                EQUAL(index.lineAt(sum + model[i] - 1), static_cast<int>(i));
            }
            sum += model[i];
        }
        EQUAL(index.total(), sum);
        EQUAL(index.lines(), static_cast<int>(model.size()));
    }
}

// --- TextView ------------------------------------------------------------------------------
// A stem of a letter, not the soft edge of one.
static bool inkInColumn(const Image& image, int x, int top, int bottom)
{
    for (int y = top; y < bottom; y++)
        if ((ui::pixelAt(image, x, y) >> 8 & 0xFF) < 0x70) return true;
    return false;
}
// Between two H is a gap of about two pixels.  The caret must stand in it, whatever the scale, the
// font and the length of the line; also in a field and next to kerned pairs.
TEST(caret_matches_glyphs)
{
    for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
        for (bool mono : {false, true}) {
            ui::begin({.scale = scale});
            auto* v = show<TextView>({900, 300});
            v->font = mono ? theme().mono : theme().body;
            v->setText(std::string(70, 'H') + "\n" + std::string(20, 'H') + "\tAVAVAV" + std::string(40, 'H'));
            Image image = v->window()->snapshot();
            float top = v->frameInWindow().y;
            for (size_t line : {0u, 1u}) {
                size_t start = line ? 71 : 0, count = line ? 67 : 70;
                for (size_t i = 0; i <= count; i++) {
                    if (line && i >= 19 && i < 28) continue;
                    v->select(start + i, start + i);
                    Rect c = v->caretRect();
                    int x = static_cast<int>(std::floor((c.x + 0.75f) * scale));
                    int a = static_cast<int>((c.y + top + 3) * scale), b = static_cast<int>((c.bottom() + top - 3) * scale);
                    if (inkInColumn(image, x, a, b)) {
                        printf("    scale %g mono %d line %zu column %zu\n", static_cast<double>(scale), mono, line, i);
                        CHECK(!"caret on a glyph");
                    }
                }
            }
        }
    }
}
TEST(click_finds_caret)
{
    for (float scale : {1.0f, 1.25f, 1.5f}) {
        ui::begin({.scale = scale});
        auto* v = show<TextView>({420, 300});
        std::string text = "The quick brown fox jumps over the lazy dog, \xD1\x83\xD0\xBA\xD1\x80\xD0\xB0\xD1\x97\xD0\xBD\xD1\x81\xD1\x8C\xD0\xBA\xD0\xB0 and "
                           "e\xCC\x81 with\ttabs\tin between, long enough for three rows.\n\nEnd";
        v->setText(text);
        Rect f = v->frameInWindow();
        for (size_t i = 0; i <= text.size(); i++) {
            if (i < text.size() && (text[i] & 0xC0) == 0x80) continue;
            v->select(i, i);
            size_t at = v->caret();
            Rect c = v->caretRect();
            ui::click(v->window(), {f.x + c.x + 0.8f, f.y + c.center().y});
            // The end of a wrapped row and the start of the next are one offset.
            if (v->caret() != at) {
                Rect again = v->caretRect();
                CHECK(std::fabs(again.x - c.x) < 0.6f && std::fabs(again.y - c.y) < 0.6f);
            }
            ui::advance(600);               // no double click
        }
    }
}

static bool same(const Image& a, const Image& b)
{
    if (a.width() != b.width() || a.height() != b.height()) return false;
    for (int y = 0; y < a.height(); y++)
        if (memcmp(a.surface()->pixels + y * a.surface()->stride, b.surface()->pixels + y * b.surface()->stride,
                   static_cast<size_t>(a.width()) * 4)) return false;
    return true;
}
// After any edits the view looks like a new view with the same text.
TEST(random_edits_look_fresh)
{
    for (unsigned seed = 1; seed <= 3; seed++) {
        ui::begin();
        std::mt19937 rnd(seed);
        auto pick = [&](size_t n) { return static_cast<size_t>(rnd() % (n ? n : 1)); };
        auto* v = show<TextView>({300, 200});
        v->lineNumbers = seed == 2;
        v->wrap = seed != 3;
        std::string start;
        for (int i = 0; i < 60; i++) start += "Line " + std::to_string(i) + std::string(pick(90), i % 3 ? 'x' : ' ') + "end\n";
        v->setText(start);
        std::string model = start;
        for (int round = 0; round < 400; round++) {
            size_t a = pick(model.size() + 1), b = std::min(model.size(), a + (pick(4) ? pick(6) : pick(200)));
            static const char* const pieces[] = {"a", " ", "\n", "word ", "\t", "\n\n\nthree\n", "a much longer piece of text that wraps ", ""};
            const char* piece = pieces[pick(8)];
            v->select(a, b);
            v->insert(piece);
            model.replace(a, b - a, piece);
            if (pick(5) == 0) {
                v->undo();
                v->redo();
            }
            if (round % 10) {
                if (round % 3 == 0) ui::wheel(v->window(), {100, 100}, static_cast<float>(pick(30)) - 15);
                continue;
            }
            CHECK(v->text() == model);
            int line = static_cast<int>(pick(static_cast<size_t>(v->document().lineCount())));
            v->select(0, 0);
            v->scrollToLine(line);
            Image edited = v->window()->snapshot();
            auto* w = Window::create({.title = "Test", .size = {300, 200}});
            auto* fresh = w->setContent<TextView>();
            fresh->lineNumbers = v->lineNumbers;
            fresh->wrap = v->wrap;
            fresh->setText(model);
            w->show();
            ui::advance(0);
            fresh->scrollToLine(line);
            v->window()->activate();
            ui::advance(3000);              // scroll bars are faded out
            edited = v->window()->snapshot();
            w->activate();
            Image other = w->snapshot();
            // Title bars differ: only one window is active.  Compare the text.
            int bar = static_cast<int>(v->frameInWindow().y);
            gfx_surface* pair[2] = {const_cast<gfx_surface*>(edited.surface()), const_cast<gfx_surface*>(other.surface())};
            for (gfx_surface* s : pair) memset(s->pixels, 0, static_cast<size_t>(bar * s->stride) * 4);
            if (!same(edited, other)) {
                CHECK(!"pictures differ");
                picture(v->window(), "differ-edited");
                picture(w, "differ-fresh");
                return;
            }
            w->destroy();
            ui::advance(0);
        }
        while (v->document().canUndo()) v->undo();
        CHECK(v->text() == start);
    }
}

TEST(editor_keys)
{
    ui::begin();
    auto* v = show<TextView>({400, 200});
    v->focus();
    int changes = 0;
    v->onChange = [&] { changes++; };
    ui::type("int main() {");
    ui::key("Enter");
    ui::key("Tab");
    ui::type("return 0;");
    ui::key("Enter");                       // keeps the indentation
    EQUAL(v->text(), "int main() {\n\treturn 0;\n\t");
    EQUAL(changes, 12 + 1 + 1 + 9 + 1);
    ui::key("Shift+Tab");
    EQUAL(v->text(), "int main() {\n\treturn 0;\n");
    ui::type("}");
    ui::key("Ctrl+Home");
    EQUAL(v->caret(), 0u);
    ui::key("Ctrl+Right");
    ui::key("Ctrl+Shift+Right");
    CHECK(v->selectedText().find("main") != std::string::npos);
    ui::key("Down");
    ui::key("End");
    EQUAL(v->caret(), 23u);
    ui::key("Home");
    ui::key("Shift+End");
    EQUAL(v->selectedText(), "return 0;");
    ui::key("Ctrl+C");
    ui::key("Ctrl+End");
    ui::key("Ctrl+V");
    EQUAL(v->text(), "int main() {\n\treturn 0;\n}return 0;");
    ui::key("Ctrl+Z");
    EQUAL(v->text(), "int main() {\n\treturn 0;\n}");
    ui::key("Ctrl+Backspace");
    ui::key("Ctrl+A");
    ui::key("Ctrl+X");
    EQUAL(v->text(), "");
    ui::key("Ctrl+Z");
    CHECK(v->text().size() > 20);
    v->readOnly = true;
    ui::key("Ctrl+A");
    ui::type("x");
    ui::key("Delete");
    CHECK(v->text().size() > 20);
    // Both lines at once.
    v->readOnly = false;
    v->setText("a\nb\nc");
    v->select(0, 3);
    ui::key("Tab");
    EQUAL(v->text(), "\ta\n\tb\nc");
    ui::key("Ctrl+Z");
    EQUAL(v->text(), "a\nb\nc");
}
TEST(editor_mouse)
{
    ui::begin();
    auto* v = show<TextView>({400, 200});
    v->setText("alpha beta gamma\nsecond line\nthird");
    auto at = [&](size_t offset) {
        v->select(offset, offset);
        Rect c = v->caretRect(), f = v->frameInWindow();
        return Point{f.x + c.x + 1, f.y + c.center().y};
    };
    Point beta = at(8), second = at(20), end = at(33);
    ui::click(v->window(), beta, 1, 2);
    EQUAL(v->selectedText(), "beta");
    ui::advance(1000);
    ui::click(v->window(), second, 1, 3);
    EQUAL(v->selectedText(), "second line\n");
    ui::advance(1000);
    ui::drag(v->window(), beta, second);
    EQUAL(v->selectionStart(), 8u);
    EQUAL(v->selectionEnd(), 20u);
    ui::advance(1000);
    ui::click(v->window(), end, 1, 1, {.shift = true});
    EQUAL(v->selectionStart(), 8u);
    EQUAL(v->selectionEnd(), 33u);
    // Text dropped from elsewhere goes where the pointer is.
    CHECK(ui::dropOn(v->window(), beta, DataBundle::text("NEW")) != DropNone);
    EQUAL(v->text(), "alpha beNEWta gamma\nsecond line\nthird");
    ui::click(v->window(), beta, 2);
    EQUAL(ui::popups().size(), 1u);
    ui::key("Escape");
    EQUAL(ui::popups().size(), 0u);
}
TEST(editor_search)
{
    ui::begin();
    auto* v = show<TextView>({400, 200});
    v->setText("one two One\ntwo one");
    CHECK(v->findNext("one", {}));
    EQUAL(v->selectionStart(), 0u);
    CHECK(v->findNext("one", {}));
    EQUAL(v->selectionStart(), 8u);
    CHECK(v->findNext("one", {.matchCase = true}));
    EQUAL(v->selectionStart(), 16u);
    CHECK(v->findNext("one", {.backwards = true}));
    EQUAL(v->selectionStart(), 8u);
    CHECK(!v->findNext("three", {}));
    EQUAL(v->replaceAll("one", "one one", {}, 22), -1);
    EQUAL(v->replaceAll("one", "1", {}, 12), -1);
    EQUAL(v->text(), "one two One\ntwo one");
    EQUAL(v->replaceAll("one", "1", {}, 13), 3);
    EQUAL(v->text(), "1 two 1\ntwo 1");
    v->undo();
    EQUAL(v->text(), "one two One\ntwo one");
}
// The blinking caret is all that is painted again.
TEST(caret_blinks_alone)
{
    ui::begin();
    auto* v = show<TextView>({600, 400});
    v->setText("text");
    v->focus();
    ui::advance(300);
    v->window()->snapshot();
    ui::clearDamage(v->window());
    int seen = 0;
    for (int i = 0; i < 30; i++) {
        ui::advance(100);
        int damage = ui::damagedPixels(v->window());
        if (damage) seen++;
        CHECK(damage <= 8 * 24);
        ui::clearDamage(v->window());
    }
    CHECK(seen >= 2 && seen <= 8);
    // It rests when the keyboard goes elsewhere.
    show<View>({100, 100});
    ui::advance(100);
    ui::clearDamage(v->window());
    ui::advance(3000);
    EQUAL(ui::damagedPixels(v->window()), 0);
}

static std::string prose(size_t bytes)
{
    std::mt19937 rnd(3);
    static const char* const words[] = {"light", "horizon", "window", "the", "of", "kernel", "a", "\xD1\x81\xD0\xB2\xD1\x96\xD1\x82\xD0\xBB\xD0\xBE", "server", "and"};
    std::string s;
    while (s.size() < bytes) {
        int n = static_cast<int>(rnd() % 40);
        for (int i = 0; i < n; i++) s += words[rnd() % 10], s += ' ';
        s += '\n';
    }
    return s;
}
// Measures are printed; the limits only catch a wrong order of growth.
static void measureEditing(const char* what, std::string text, bool wrap)
{
    ui::begin();
    auto* v = show<TextView>({900, 700});
    v->wrap = wrap;
    double t0 = milliseconds();
    v->setText(text);
    v->window()->snapshot();
    double load = milliseconds() - t0;
    v->focus();
    double worst = 0, sum = 0;
    const int keys = 60;
    v->select(text.size() / 2, text.size() / 2);
    v->window()->snapshot();
    t0 = milliseconds();
    for (int i = 0; i < keys; i++) {
        double t = milliseconds();
        ui::type(i % 20 == 19 ? " " : "k");
        v->window()->snapshot();
        double d = milliseconds() - t;
        worst = std::max(worst, d);
        sum += d;
    }
    double scrolling = 0;
    for (int i = 0; i < 60; i++) {
        double t = milliseconds();
        ui::wheel(v->window(), {400, 300}, i % 2 ? 40 : -90);
        v->window()->snapshot();
        scrolling = std::max(scrolling, milliseconds() - t);
    }
    t0 = milliseconds();
    ui::key("Ctrl+End");
    v->window()->snapshot();
    double end = milliseconds() - t0;
    EQUAL(v->caret(), v->document().length());
    printf("    %s, %zu bytes: first picture %.1f ms, key %.1f ms (worst %.1f), scroll at most %.1f ms, to the end %.1f ms\n",
           what, text.size(), load, sum / keys, worst, scrolling, end);
    CHECK(sum / keys < 150);
    CHECK(scrolling < 400);
}
TEST(large_text)
{
    measureEditing("5 MB of prose, wrapped", prose(5 << 20), true);
    measureEditing("5 MB of prose", prose(5 << 20), false);
}
TEST(large_line)
{
    std::string one = prose(5 << 20);
    for (char& c : one)
        if (c == '\n') c = ' ';
    measureEditing("5 MB in one line", one, true);
}

// --- TextField ------------------------------------------------------------------------------
TEST(field_editing)
{
    ui::begin();
    auto* f = show<TextField>({300, 80}, "report.txt");
    std::string changed, submitted;
    int cancelled = 0;
    f->onChange = [&](const std::string& s) { changed = s; };
    f->onSubmit = [&](const std::string& s) { submitted = s; };
    f->onCancel = [&] { cancelled++; };
    f->focus();
    f->selectStem();
    EQUAL(f->selectionEnd(), 6);
    ui::type("notes");
    EQUAL(f->text(), "notes.txt");
    EQUAL(changed, "notes.txt");
    ui::key("Ctrl+Z");
    EQUAL(f->text(), "report.txt");
    ui::key("Ctrl+Shift+Z");
    EQUAL(f->text(), "notes.txt");
    ui::key("Home");
    ui::key("Delete");
    ui::key("Shift+End");
    ui::key("Ctrl+X");
    EQUAL(f->text(), "");
    ui::key("Ctrl+V");
    EQUAL(f->text(), "otes.txt");
    ui::key("Enter");
    EQUAL(submitted, "otes.txt");
    ui::key("Escape");
    EQUAL(cancelled, 1);
    f->maxLength = 10;
    ui::type("abcdef");
    EQUAL(f->text(), "otes.txtab");
    f->accepts = [](const std::string& s) { return s.find('/') == std::string::npos; };
    ui::key("Backspace");
    ui::type("/");
    EQUAL(f->text(), "otes.txta");
    f->setText("line\nbreak");
    CHECK(f->text().find('\n') == std::string::npos);
}
TEST(field_secure)
{
    ui::begin();
    clipboard::setText("before");
    auto* f = show<TextField>({300, 80});
    f->secure = true;
    f->focus();
    ui::type("s3cret");
    ui::key("Ctrl+A");
    ui::key("Ctrl+C");
    ui::key("Ctrl+X");
    EQUAL(f->text(), "s3cret");
    std::string got;
    clipboard::getText([&](std::string s) { got = s; });
    ui::advance(0);
    EQUAL(got, "before");
    CHECK(f->accessibleText().find("s3cret") == std::string::npos);
}
TEST(field_mouse)
{
    ui::begin();
    auto* w = Window::create({.title = "Test", .size = {300, 90}});
    auto* box = w->setContent<VStack>(4, Insets(10));
    auto* f = box->add<TextField>("one two three");
    w->show();
    ui::advance(0);
    ui::click(f, 1, 2);
    EQUAL(f->selectionEnd() - f->selectionStart() > 0, true);
    ui::advance(1000);
    ui::click(f, 1, 3);
    EQUAL(f->selectionStart(), 0);
    EQUAL(f->selectionEnd(), 13);
    CHECK(f->focused());
    // Clicks and carets agree here too, at every offset.
    Rect r = f->frameInWindow();
    int last = 0;
    ui::advance(1000);
    for (float x = r.x + 2; x < r.x + 110; x += 1) {
        ui::click(w, {x, r.center().y});
        CHECK(f->selectionStart() >= last && f->selectionStart() - last <= 1);
        last = f->selectionStart();
        ui::advance(1000);
    }
    EQUAL(last, 13);
}
