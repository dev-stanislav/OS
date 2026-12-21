// TextDocument and the UTF-8 editing helpers against simple reference models.
#include <minikit/text.h>

#include "../../../lib/minikit/src/text/unicode.h"
#include "check.h"

using mk::TextDocument;
namespace utf = mk::utf;
static constexpr size_t npos = TextDocument::npos;

static uint32_t seed = 12345;
static uint32_t rnd(uint32_t below)
{
    seed = seed * 1103515245 + 12345;
    return below ? (seed >> 8) % below : 0;
}

static void verify(const TextDocument& d, const std::string& ref)
{
    CHECK(d.length() == ref.size());
    CHECK(d.text() == ref);
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < ref.size(); i++)
        if (ref[i] == '\n') starts.push_back(i + 1);
    CHECK(d.lineCount() == static_cast<int>(starts.size()));
    if (d.lineCount() != static_cast<int>(starts.size())) return;
    for (size_t k = 0; k < starts.size(); k++) {
        int line = static_cast<int>(k);
        size_t end = k + 1 < starts.size() ? starts[k + 1] - 1 : ref.size();
        CHECK(d.lineStart(line) == starts[k]);
        CHECK(d.lineEnd(line) == end);
        CHECK(d.lineAt(starts[k]) == line);
        CHECK(d.lineAt(end) == line);
    }
}
static std::string randomText(uint32_t max)
{
    static const char* const parts[] = {"a", "b", " ", "\n", "word", "\n\n", "\xC3\xA4", "\xF0\x9F\x98\x80", "Xy z", "\t"};
    std::string s;
    for (uint32_t n = rnd(max + 1); n > 0; n--) s += parts[rnd(10)];
    return s;
}

TEST(document_random_edits_and_undo)
{
    for (int round = 0; round < 20; round++) {
        TextDocument d;
        std::string ref = randomText(200), origin = ref;
        d.setText(ref);
        verify(d, ref);
        // Mirrors the text through onEdit, like a view does.
        std::string mirror = ref;
        d.onEdit = [&](size_t start, size_t removed, size_t inserted) {
            mirror.replace(start, removed, d.text(start, start + inserted));
        };
        std::vector<std::string> history{ref};
        for (int i = 0; i < 300; i++) {
            size_t a = rnd(static_cast<uint32_t>(ref.size()) + 1);
            size_t b = std::min(ref.size(), a + (rnd(3) ? 0 : rnd(20)));
            std::string t = randomText(rnd(8) ? 3 : 60);
            if (a == b && t.empty()) continue;
            d.replace(a, b, t);
            ref.replace(a, b - a, t);
            history.push_back(ref);
            if (i % 10 == 0) verify(d, ref);
            CHECK(d.text(a, a + 30) == ref.substr(a, 30));
        }
        verify(d, ref);
        CHECK(mirror == ref);
        for (size_t k = history.size() - 1; k-- > 0;) {
            CHECK(d.canUndo());
            d.undo();
            CHECK(d.length() == history[k].size());
            if (k % 7 == 0) CHECK(d.text() == history[k]);
        }
        CHECK(!d.canUndo());
        CHECK(!d.modified());
        verify(d, origin);
        for (size_t k = 1; k < history.size(); k++) {
            d.redo();
            if (k % 7 == 0) CHECK(d.text() == history[k]);
        }
        CHECK(!d.canRedo());
        verify(d, ref);
        CHECK(mirror == ref);
    }
}
TEST(document_random_merged_typing)
{
    // Whatever is merged, undo returns to the origin and redo to the end.
    for (int round = 0; round < 50; round++) {
        TextDocument d;
        d.setText("one two\nthree");
        size_t caret = 3;
        for (int i = 0; i < 200; i++) {
            uint32_t action = rnd(12);
            if (action == 0) caret = rnd(static_cast<uint32_t>(d.length()) + 1);
            else if (action < 3 && caret > 0) d.replace(caret - 1, caret, "", true), caret--;
            else if (action == 3 && caret < d.length()) d.replace(caret, caret + 1, "", true);
            else if (action == 4) d.replace(caret, caret, "\n", true), caret++;
            else if (action == 5 && d.canUndo()) caret = d.undo();
            else d.replace(caret, caret, rnd(4) ? "x" : " ", true), caret++;
        }
        d.replace(0, 0, "!", true);     // drops what could still be redone
        std::string end = d.text();
        int undone = 0, redone = 0;
        while (d.canUndo()) d.undo(), undone++;
        CHECK(d.text() == "one two\nthree");
        while (d.canRedo()) d.redo(), redone++;
        EQUAL(redone, undone);
        CHECK(d.text() == end);
        verify(d, end);
    }
}
TEST(document_undo_groups)
{
    TextDocument d;
    d.setText("");
    std::string typed = "hello big world";
    for (size_t i = 0; i < typed.size(); i++) d.replace(i, i, typed.substr(i, 1), true);
    d.undo();
    EQUAL(d.text(), "hello big ");
    d.undo();
    EQUAL(d.text(), "hello ");
    d.redo();
    EQUAL(d.text(), "hello big ");
    d.replace(10, 10, "x", true);
    CHECK(!d.canRedo());
    for (size_t i = 11; i > 6; i--) d.replace(i - 1, i, "", true);
    EQUAL(d.text(), "hello ");
    EQUAL(d.undo(), 11u);
    EQUAL(d.text(), "hello big x");

    d.setText("abc");
    CHECK(!d.canUndo());
    d.beginGroup();
    d.replace(0, 1, "1");
    d.beginGroup();
    d.replace(1, 2, "2");
    d.endGroup();
    d.replace(2, 3, "3");
    d.endGroup();
    EQUAL(d.text(), "123");
    d.undo();
    EQUAL(d.text(), "abc");
    CHECK(!d.canUndo());
    d.redo();
    EQUAL(d.text(), "123");

    // An empty edit ends the typing step.
    d.setText("");
    d.replace(0, 0, "a", true);
    d.replace(1, 1, "");
    d.replace(1, 1, "b", true);
    d.undo();
    EQUAL(d.text(), "a");
}
TEST(document_modified)
{
    TextDocument d;
    d.setText("x");
    CHECK(!d.modified());
    d.replace(1, 1, "a", true);
    CHECK(d.modified());
    d.markSaved();
    d.replace(2, 2, "b", true);         // must not merge into the saved state
    CHECK(d.modified());
    d.undo();
    CHECK(!d.modified());
    EQUAL(d.text(), "xa");
    d.undo();
    CHECK(d.modified());
    d.replace(0, 0, "new");             // the saved state is now unreachable
    d.undo();
    CHECK(d.modified());
    uint64_t v = d.version();
    d.redo();
    CHECK(d.version() != v);
}
static size_t slowFind(const std::string& s, const std::string& n, size_t from, bool back, bool wrap)
{
    if (back) {
        size_t hit = from >= n.size() ? s.rfind(n, from - n.size()) : npos;
        return hit == npos && wrap ? s.rfind(n) : hit;
    }
    size_t hit = s.find(n, from);
    return hit == npos && wrap ? s.find(n) : hit;
}
TEST(document_find)
{
    TextDocument d;
    d.setText("The cat, the Cattle; cat \xC3\x84pfel \xC3\xA4pfel \xD0\x96\xD1\x83\xD0\xBA cat_x cat");
    EQUAL(d.find("cat", 0, {}), 4u);
    EQUAL(d.find("cat", 5, {}), 13u);
    EQUAL(d.find("cat", 5, {.matchCase = true}), 21u);
    EQUAL(d.find("cat", 5, {.wholeWord = true}), 21u);
    size_t last = d.length() - 3;
    EQUAL(d.find("cat", 22, {.wholeWord = true}), last);
    EQUAL(d.find("CAT", d.length(), {.backwards = true}), last);
    EQUAL(d.find("cat", last, {.wholeWord = true, .backwards = true}), 21u);
    EQUAL(d.find("cat", last + 1, {.wrap = true}), 4u);
    EQUAL(d.find("cat", last + 1, {.wrap = false}), npos);
    EQUAL(d.find("\xC3\xA4PFEL", 0, {}), 25u);
    EQUAL(d.find("\xC3\xA4pfel", 0, {.matchCase = true}), 32u);
    EQUAL(d.find("\xD0\xB6\xD0\xA3", 0, {}), 39u);
    EQUAL(d.find("", 0, {}), npos);
    EQUAL(d.find("nothing", 0, {}), npos);

    for (int round = 0; round < 40; round++) {
        std::string ref;
        for (int i = 0; i < 300; i++) ref += "abn\n"[rnd(4)];
        d.setText(ref);
        d.replace(100, 120, "aa");
        ref.replace(100, 20, "aa");
        for (int i = 0; i < 50; i++) {
            std::string n;
            for (uint32_t k = 1 + rnd(5); k > 0; k--) n += "abn\n"[rnd(4)];
            size_t from = rnd(static_cast<uint32_t>(ref.size()) + 1);
            bool back = rnd(2), wrap = rnd(2), matchCase = rnd(2);
            size_t expected = slowFind(ref, n, from, back, wrap);
            EQUAL(d.find(n, from, {.matchCase = matchCase, .backwards = back, .wrap = wrap}), expected);
        }
    }
}
TEST(document_edges)
{
    TextDocument d;
    EQUAL(d.lineCount(), 1);
    EQUAL(d.text(), "");
    d.replace(5, 9, "abc");             // clamped
    EQUAL(d.text(), "abc");
    EQUAL(d.text(2, 100), "c");
    EQUAL(d.text(9, 3), "");
    EQUAL(d.lineStart(-3), 0u);
    EQUAL(d.lineStart(7), 3u);
    EQUAL(d.lineEnd(7), 3u);
    EQUAL(d.lineAt(100), 0);
    CHECK(d.find("\xFF", 0, {}) == npos);
    d.setText("a\xFFz\xE2\x82");        // invalid UTF-8 is kept byte by byte
    EQUAL(d.find("\xFFZ", 0, {}), 1u);
    EQUAL(d.lineText(0), "a\xFFz\xE2\x82");
    d.undo();
    d.redo();
    EQUAL(d.length(), 5u);
    d.endGroup();                       // unbalanced calls are harmless
}
TEST(unicode_decoding)
{
    std::string s = "a\xC3\xA4\xE2\x82\xAC\xF0\x9F\x98\x80\x80\xC0\xAF\xED\xA0\x80\xE2\x82";
    char32_t expected[] = {'a', 0xE4, 0x20AC, 0x1F600, 0xDC80, 0xDCC0, 0xDCAF, 0xDCED, 0xDCA0, 0xDC80, 0xDCE2, 0xDC82};
    size_t i = 0;
    for (char32_t c : expected) EQUAL(utf::decode(s, &i), c);
    EQUAL(i, s.size());
    EQUAL(utf::length(s), 12);
    std::string round;
    for (char32_t c : {U'a', U'\u00E4', U'\u20AC', U'\U0001F600'}) utf::append(round, c);
    EQUAL(round, s.substr(0, 10));
}
TEST(unicode_graphemes)
{
    std::vector<std::string> clusters = {
        "a", "e\xCC\x81", "\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB",       // woman + laptop
        "\xF0\x9F\x87\xA9\xF0\x9F\x87\xAA", "\xF0\x9F\x87\xAB\xF0\x9F\x87\xB7", // two flags
        "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", "\r\n", "\n", "\xE2\x9D\xA4\xEF\xB8\x8F", "b",
        "\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB", "\xED\x95\x9C", "\xFF", "\n"};
    std::string s;
    std::vector<size_t> bounds{0};
    for (auto& c : clusters) s += c, bounds.push_back(s.size());
    size_t p = 0;
    for (size_t k = 1; k < bounds.size(); k++) {
        p = utf::nextGrapheme(s, p);
        EQUAL(p, bounds[k]);
        EQUAL(utf::prevGrapheme(s, bounds[k]), bounds[k - 1]);
    }
    // Any byte soup: forwards and backwards visit the same positions.
    for (int round = 0; round < 300; round++) {
        std::string soup;
        for (int i = 0; i < 30; i++)
            soup += rnd(3) ? clusters[rnd(static_cast<uint32_t>(clusters.size()))] : std::string(1, static_cast<char>(rnd(256)));
        std::vector<size_t> stops{0};
        while (stops.back() < soup.size()) {
            size_t next = utf::nextGrapheme(soup, stops.back());
            CHECK(next > stops.back());
            stops.push_back(next);
        }
        for (size_t k = stops.size() - 1; k > 0; k--) EQUAL(utf::prevGrapheme(soup, stops[k]), stops[k - 1]);
    }
}
TEST(unicode_words)
{
    std::string s = "foo_bar  += \xC3\xA4\xC3\xB6x (y)";
    EQUAL(utf::nextWord(s, 0), 7u);
    EQUAL(utf::nextWord(s, 7), 11u);
    EQUAL(utf::nextWord(s, 11), 17u);
    EQUAL(utf::prevWord(s, 17), 12u);
    EQUAL(utf::prevWord(s, 12), 9u);
    EQUAL(utf::prevWord(s, 9), 0u);
    size_t a, b;
    utf::wordAt(s, 13, &a, &b);
    CHECK(a == 12 && b == 17);
    utf::wordAt(s, 8, &a, &b);
    CHECK(a == 7 && b == 9);
    utf::wordAt(s, s.size(), &a, &b);
    CHECK(a == s.size() - 1 && b == s.size());
    EQUAL(utf::folded("STRASSE \xC3\x9C\xC5\xB9\xCE\xA9\xD0\x81"), "strasse \xC3\xBC\xC5\xBA\xCF\x89\xD1\x91");
    EQUAL(utf::clean("a\r\nb\tc\x01\x7F", utf::Breaks::Space), "a b c");
    EQUAL(utf::clean("a\r\nb\rc\t", utf::Breaks::Keep), "a\nb\nc\t");
}
TEST(document_speed)
{
    std::string line = "The quick brown fox jumps over the lazy dog, line after line.\n", big;
    while (big.size() < 50u << 20) big += line;
    TextDocument d;
    double t = milliseconds();
    d.setText(big);
    double load = milliseconds() - t;
    t = milliseconds();
    for (size_t i = 0; i < 10000; i++) d.replace(1000 + i, 1000 + i, "x", true);
    double typing = milliseconds() - t;
    t = milliseconds();
    for (int i = 0; i < 20; i++) d.replace(i % 2 ? 10 : d.length() - 10, i % 2 ? 11 : d.length() - 9, "y\n");
    double jumps = (milliseconds() - t) / 20;
    t = milliseconds();
    CHECK(d.find("not there", 0, {}) == npos);
    double search = milliseconds() - t;
    printf("    50 MB, %d lines: load %.0f ms, 10000 keys %.1f ms, edit after a jump %.1f ms, search %.0f ms\n",
           d.lineCount(), load, typing, jumps, search);
    CHECK(typing < 2000);
    CHECK(jumps < 500);
}

int main(int argc, char** argv) { return runTests(argc, argv); }
