#include "encoding.h"
#include "html.h"
#include <algorithm>

#include "test.h"

using namespace web;

TEST(encoding_labels) {
    Encoding e;
    CHECK(findEncoding(" UTF-8 ", &e) && e.kind == Encoding::Utf8);
    CHECK(findEncoding("Windows-1251", &e) && std::string(e.name()) == "windows-1251");
    CHECK(findEncoding("latin1", &e) && std::string(e.name()) == "windows-1252");
    CHECK(findEncoding("ISO-8859-1", &e) && std::string(e.name()) == "windows-1252");
    CHECK(findEncoding("koi8-u", &e) && std::string(e.name()) == "koi8-u");
    CHECK(findEncoding("KOI8-R", &e) && std::string(e.name()) == "koi8-r");
    CHECK(findEncoding("iso-8859-5", &e) && std::string(e.name()) == "iso-8859-5");
    CHECK(findEncoding("utf-16", &e) && e.kind == Encoding::Utf16LE);
    CHECK(!findEncoding("shift_jis", &e));
    CHECK(encodingFromContentType("text/html; charset=\"koi8-u\"", &e) &&
          std::string(e.name()) == "koi8-u");
    CHECK(encodingFromContentType("text/html;charset=windows-1251", &e));
    CHECK(!encodingFromContentType("text/html", &e));
}

TEST(encoding_single_byte) {
    Encoding e;
    CHECK(findEncoding("windows-1251", &e));
    // "Привіт, Їжак" in windows-1251
    CHECK_EQ(decodeAll("\xCF\xF0\xE8\xE2\xB3\xF2, \xAF\xE6\xE0\xEA", e), std::string("Привіт, Їжак"));
    CHECK_EQ(encodeText("Привіт €", e), std::string("\xCF\xF0\xE8\xE2\xB3\xF2 \x88"));
    CHECK_EQ(encodeText("日", e), std::string("&#26085;"));
    CHECK(findEncoding("koi8-u", &e));
    CHECK_EQ(decodeAll("\xF0\xD2\xC9\xD7\xA6\xD4", e), std::string("Привіт"));
    CHECK(findEncoding("windows-1252", &e));
    CHECK_EQ(decodeAll("caf\xE9 \x80 \x93q\x94 \x81", e), std::string("café € “q” \xC2\x81"));
    CHECK(findEncoding("iso-8859-2", &e));
    CHECK_EQ(decodeAll("\xB1\xE6\xEA\xB3", e), std::string("ąćęł"));
    CHECK(findEncoding("iso-8859-5", &e));
    CHECK_EQ(decodeAll("\xBF\xE0\xD8", e), std::string("При"));
}

TEST(encoding_utf8_streaming) {
    std::string text = "aż Привіт 日本 😀 end";
    for (size_t chunk = 1; chunk <= 5; chunk++) {
        Decoder d;
        std::string out;
        for (size_t i = 0; i < text.size(); i += chunk) {
            size_t n = std::min(chunk, text.size() - i);
            d.decode(text.data() + i, n, i + n >= text.size(), out);
        }
        CHECK_EQ(out, text);
    }
    CHECK_EQ(decodeAll("a\xFFz\xC3", Encoding()), std::string("a\xEF\xBF\xBDz\xEF\xBF\xBD"));
    CHECK_EQ(decodeAll("\xE2\x82", Encoding()), std::string("\xEF\xBF\xBD\xEF\xBF\xBD"));
    CHECK_EQ(decodeAll("\xED\xA0\x80", Encoding()).substr(0, 3), std::string("\xEF\xBF\xBD"));
}

TEST(encoding_utf16) {
    Encoding e;
    std::string le("\xFF\xFEh\0i\0\x3D\xD8\x00\xDE\x1F\x04", 12);
    size_t bom = sniffBom(le, &e);
    CHECK_EQ(bom, size_t(2));
    CHECK(e.kind == Encoding::Utf16LE);
    for (size_t chunk : {1u, 2u, 3u, 100u}) {
        Decoder d(e);
        std::string out;
        for (size_t i = bom; i < le.size(); i += chunk) {
            size_t n = std::min(chunk, le.size() - i);
            d.decode(le.data() + i, n, i + n >= le.size(), out);
        }
        CHECK_EQ(out, std::string("hi😀П"));
    }
    std::string be("\xFE\xFF\x04\x1F\xD8\x3D", 6);
    CHECK_EQ(sniffBom(be, &e), size_t(2));
    CHECK_EQ(decodeAll(sv(be).substr(2), e), std::string("П\xEF\xBF\xBD"));
    CHECK_EQ(sniffBom("\xEF\xBB\xBFx", &e), size_t(3));
}

TEST(encoding_prescan) {
    Encoding e;
    CHECK(prescanMeta("<html><head><meta charset=koi8-u>", &e) && std::string(e.name()) == "koi8-u");
    CHECK(prescanMeta("<!-- <meta charset=koi8-r> --><META HTTP-EQUIV='Content-Type' "
                      "CONTENT='text/html; charset=windows-1251'>", &e));
    CHECK_EQ(std::string(e.name()), std::string("windows-1251"));
    // content without http-equiv does not count
    CHECK(!prescanMeta("<meta content='text/html; charset=windows-1251'>", &e));
    CHECK(!prescanMeta("<p title='<meta charset=koi8-u>'>", &e));
    CHECK(prescanMeta("<title a=\">\"><meta charset=\"utf-16\">", &e) && e.kind == Encoding::Utf8);
    CHECK(!prescanMeta("<meta charset=nonsense>", &e));
}

TEST(encoding_guess) {
    CHECK(guessEncoding("plain ascii").kind == Encoding::Utf8);
    CHECK(guessEncoding("Привіт").kind == Encoding::Utf8);
    Encoding w;
    findEncoding("windows-1251", &w);
    Encoding k;
    findEncoding("koi8-u", &k);
    std::string text = "Це доволі довгий український текст для перевірки визначення кодування.";
    CHECK(guessEncoding(encodeText(text, w)) == w);
    CHECK(guessEncoding(encodeText(text, k)) == k);
    CHECK_EQ(std::string(guessEncoding("caf\xE9 au lait, na\xEFve, d\xE9j\xE0 vu, \xFC" "ber").name()),
             std::string("windows-1252"));
}

TEST(html_meta_charset_callback) {
    Document doc;
    HtmlParser parser(&doc);
    std::string seen;
    parser.onEncoding = [&](const Encoding& e) { seen = e.name(); };
    parser.feed("<!DOCTYPE html><meta http-equiv=Content-Type content='text/html; charset=KOI8-U'>");
    parser.finish();
    CHECK_EQ(seen, std::string("koi8-u"));
}

TEST(html_hostile_nesting_is_linear) {
    // Deep nesting must neither overflow the stack nor take quadratic time.
    std::string html;
    for (int i = 0; i < 100000; i++) html += "<div><b><span>";
    html += "x";
    for (int i = 0; i < 50000; i++) html += "</span></b></div>";
    Document doc;
    parseHtml(&doc, html);
    int maxDepth = 0;
    size_t count = 0;
    for (Node* n = doc.firstChild; n; n = n->nextInOrder()) {
        int depth = 0;
        for (Node* p = n->parent; p; p = p->parent) depth++;
        maxDepth = std::max(maxDepth, depth);
        count++;
    }
    CHECK(maxDepth <= kMaxTreeDepth + 8);
    CHECK(count > 300000);
    std::string table;
    for (int i = 0; i < 20000; i++) table += "<table><tr><td><a><i>";
    Document doc2;
    parseHtml(&doc2, table);
    CHECK(doc2.body() != nullptr);
    std::string fmt;
    for (int i = 0; i < 50000; i++) fmt += "<b><i><a href=" + std::to_string(i) + "><p>";
    for (int i = 0; i < 50000; i++) fmt += "</b></a></i>";
    Document doc3;
    parseHtml(&doc3, fmt);
    CHECK(doc3.body() != nullptr);
}
