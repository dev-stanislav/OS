// CSS syntax, selectors, media queries and the cascade.
#include <cmath>

#include "support.h"

using namespace web;

static std::string tokenTypes(std::string_view css) {
    static const char* const kNames[] = {
        "ident", "function", "at", "hash", "string", "badstring", "url", "badurl", "delim", "number",
        "percentage", "dimension", "ws", "cdo", "cdc", "colon", "semicolon", "comma", "[", "]", "(", ")",
        "{", "}", "eof",
    };
    std::string out;
    for (const CssToken& t : tokenizeCss(css)) {
        if (!out.empty()) out += ' ';
        out += kNames[t.type];
        if (t.type == CssToken::Ident || t.type == CssToken::Function || t.type == CssToken::Hash ||
            t.type == CssToken::String || t.type == CssToken::Url || t.type == CssToken::AtKeyword)
            out += "(" + t.text + ")";
        else if (t.type == CssToken::Delim) out += std::string("(") + t.delim + ")";
        else if (t.type == CssToken::Number || t.type == CssToken::Percentage) out += "(" + formatNumber(t.number) + ")";
        else if (t.type == CssToken::Dimension) out += "(" + formatNumber(t.number) + t.text + ")";
    }
    return out;
}

TEST(css_tokenizer) {
    CHECK_EQ(tokenTypes("a{b:c}"), std::string("ident(a) { ident(b) colon ident(c) }"));
    CHECK_EQ(tokenTypes("12px -3.5em +.5 1e3 50% 2E-1x"),
             std::string("dimension(12px) ws dimension(-3.5em) ws number(0.5) ws number(1000) ws percentage(50) "
                         "ws dimension(0.2x)"));
    CHECK_EQ(tokenTypes("#fff #1a2 #-x # .5.5"),
             std::string("hash(fff) ws hash(1a2) ws hash(-x) ws delim(#) ws number(0.5) number(0.5)"));
    CHECK_EQ(tokenTypes("url(a.png) url( 'b c' ) url(a b)"),
             std::string("url(a.png) ws function(url) ws string(b c) ws ) ws badurl"));
    CHECK_EQ(tokenTypes("'a\\'b' \"c\\\nd\" 'e\nf"),
             std::string("string(a'b) ws string(cd) ws badstring ws ident(f)"));
    CHECK_EQ(tokenTypes("--x -a -1 - a\\41 b \\31 23"),
             std::string("ident(--x) ws ident(-a) ws number(-1) ws delim(-) ws ident(aAb) ws ident(123)"));
    CHECK_EQ(tokenTypes("/* c */a/**/b<!-- -->@media @ 1-1 u+1"),
             std::string("ident(a) ident(b) cdo ws cdc at(media) ws delim(@) ws number(1) number(-1) ws "
                         "ident(u) number(1)"));
    CHECK_EQ(tokenTypes("rgb(1,2 , 3) calc(1px + 2%)"),
             std::string("function(rgb) number(1) comma number(2) ws comma ws number(3) ) ws function(calc) "
                         "dimension(1px) ws delim(+) ws percentage(2) )"));
    CHECK_EQ(tokenTypes("/* unterminated"), std::string(""));
    CHECK_EQ(tokenTypes("a\\"), std::string("ident(a\xEF\xBF\xBD)"));
}

static uint32_t specificity(const char* selector) {
    AtomTable atoms;
    std::vector<CssToken> tokens = tokenizeCss(selector);
    std::vector<Selector> list;
    if (!parseSelectorList(tokens.data(), tokens.data() + tokens.size(), atoms, &list) || list.size() != 1)
        return 0xffffffff;
    return list[0].specificity;
}

TEST(css_selector_parsing) {
    CHECK_EQ(specificity("*"), 0u);
    CHECK_EQ(specificity("li"), 1u);
    CHECK_EQ(specificity("ul li"), 2u);
    CHECK_EQ(specificity("ul ol+li"), 3u);
    CHECK_EQ(specificity("h1 + *[rel=up]"), 0x101u);
    CHECK_EQ(specificity("ul ol li.red"), 0x103u);
    CHECK_EQ(specificity("li.red.level"), 0x201u);
    CHECK_EQ(specificity("#x34y"), 0x10000u);
    CHECK_EQ(specificity("#s12:not(foo)"), 0x10001u);
    CHECK_EQ(specificity(".foo :is(.bar, #baz)"), 0x10100u);
    CHECK_EQ(specificity(":where(#a, .b) p"), 1u);
    CHECK_EQ(specificity("a:hover::before"), 0x102u);
    CHECK_EQ(specificity("li:nth-child(2n+1 of .x)"), 0x201u);
    CHECK_EQ(specificity("a >"), 0xffffffffu);
    CHECK_EQ(specificity("a,,b"), 0xffffffffu);
    CHECK_EQ(specificity("::nonsense"), 0xffffffffu);
    CHECK_EQ(specificity(":unknown-class"), 0xffffffffu);
    CHECK_EQ(specificity("a::before:hover"), 0xffffffffu);
    CHECK_EQ(specificity("[a=1 x]"), 0xffffffffu);
    CHECK_EQ(specificity("#1a"), 0xffffffffu);
    CHECK_EQ(specificity(":nth-child(2n + )"), 0xffffffffu);
    CHECK_EQ(specificity("svg|rect"), 1u);
    CHECK_EQ(specificity("*|*"), 0u);
}

static std::string matching(StyledDoc& d, const char* selector) {
    std::vector<CssToken> tokens = tokenizeCss(selector);
    std::vector<Selector> list;
    if (!parseSelectorList(tokens.data(), tokens.data() + tokens.size(), d.doc.atoms, &list)) return "INVALID";
    std::string out;
    MatchContext ctx;
    for (Node* n = d.doc.firstChild; n; n = n->nextInOrder()) {
        Element* e = n->asElement();
        if (!e || !e->id) continue;
        for (const Selector& s : list) {
            ctx.steps = 0;
            if (matchesSelector(s, e, ctx)) {
                if (!out.empty()) out += ' ';
                out += *e->id;
                break;
            }
        }
    }
    return out;
}

TEST(css_selector_matching) {
    StyledDoc d(R"(<!DOCTYPE html><html id=root lang="uk-UA"><body id=body>
<div id=d1 class="a b" title="Hello World" data-x="en-US">
  <p id=p1 class=a>one</p><p id=p2>two <span id=s1 class=b>x</span></p><p id=p3 class="c"></p>
  <ul id=ul><li id=l1>1</li><li id=l2 class=sel>2</li><li id=l3>3</li><li id=l4 class=sel>4</li><li id=l5>5</li></ul>
</div>
<form id=f><input id=i1 type=TEXT required><input id=i2 type=checkbox checked disabled>
<a id=a1 href=x>l</a><a id=a2>n</a><select id=sel><option id=o1 selected>a<option id=o2>b</select>
<fieldset id=fs disabled><legend><input id=i3></legend><input id=i4></fieldset><textarea id=ta readonly></textarea></form>
<details id=det open><summary id=sum>s</summary></details>
</body></html>)");
    Element* i2 = d.byId("i2");
    i2->state |= ES_CHECKED;
    CHECK_EQ(matching(d, "p"), std::string("p1 p2 p3"));
    CHECK_EQ(matching(d, ".a"), std::string("d1 p1"));
    CHECK_EQ(matching(d, ".a.b"), std::string("d1"));
    CHECK_EQ(matching(d, "div > p"), std::string("p1 p2 p3"));
    CHECK_EQ(matching(d, "div span"), std::string("s1"));
    CHECK_EQ(matching(d, "body > span"), std::string(""));
    CHECK_EQ(matching(d, "p + p"), std::string("p2 p3"));
    CHECK_EQ(matching(d, "p ~ p"), std::string("p2 p3"));
    CHECK_EQ(matching(d, "p.a ~ ul"), std::string("ul"));
    CHECK_EQ(matching(d, "p:first-child"), std::string("p1"));
    CHECK_EQ(matching(d, "li:last-child"), std::string("l5"));
    CHECK_EQ(matching(d, "li:nth-child(odd)"), std::string("l1 l3 l5"));
    CHECK_EQ(matching(d, "li:nth-child(2n)"), std::string("l2 l4"));
    CHECK_EQ(matching(d, "li:nth-child(-n+2)"), std::string("l1 l2"));
    CHECK_EQ(matching(d, "li:nth-child(n+4)"), std::string("l4 l5"));
    CHECK_EQ(matching(d, "li:nth-child(3)"), std::string("l3"));
    CHECK_EQ(matching(d, "li:nth-last-child(2)"), std::string("l4"));
    CHECK_EQ(matching(d, "li:nth-child(2 of .sel)"), std::string("l4"));
    CHECK_EQ(matching(d, "p:nth-of-type(2)"), std::string("p2"));
    CHECK_EQ(matching(d, "ul:last-of-type"), std::string("ul"));
    CHECK_EQ(matching(d, "span:only-child"), std::string("s1"));
    CHECK_EQ(matching(d, "ul:only-of-type"), std::string("ul"));
    CHECK_EQ(matching(d, "p:empty"), std::string("p3"));
    CHECK_EQ(matching(d, ":root"), std::string("root"));
    CHECK_EQ(matching(d, "p:not(.a)"), std::string("p2 p3"));
    CHECK_EQ(matching(d, "p:not(.a, .c)"), std::string("p2"));
    CHECK_EQ(matching(d, ":is(ul, p.a) , #s1"), std::string("p1 s1 ul"));
    CHECK_EQ(matching(d, ":where(li).sel"), std::string("l2 l4"));
    CHECK_EQ(matching(d, "p:has(span)"), std::string("p2"));
    CHECK_EQ(matching(d, "div:has(> ul > .sel)"), std::string("d1"));
    CHECK_EQ(matching(d, "p:has(+ ul)"), std::string("p3"));
    CHECK_EQ(matching(d, "li:has(~ .sel)"), std::string("l1 l2 l3"));
    CHECK_EQ(matching(d, "[title]"), std::string("d1"));
    CHECK_EQ(matching(d, "[title='Hello World']"), std::string("d1"));
    CHECK_EQ(matching(d, "[title=\"hello world\" i]"), std::string("d1"));
    CHECK_EQ(matching(d, "[title=hello]"), std::string(""));
    CHECK_EQ(matching(d, "[title~=World]"), std::string("d1"));
    CHECK_EQ(matching(d, "[title^=Hell]"), std::string("d1"));
    CHECK_EQ(matching(d, "[title$=rld]"), std::string("d1"));
    CHECK_EQ(matching(d, "[title*='lo W']"), std::string("d1"));
    CHECK_EQ(matching(d, "[data-x|=en]"), std::string("d1"));
    CHECK_EQ(matching(d, "[title^='']"), std::string(""));
    CHECK_EQ(matching(d, "input[type=text]"), std::string("i1"));   // type compares case-insensitively
    CHECK_EQ(matching(d, ":checked"), std::string("i2 o1"));
    CHECK_EQ(matching(d, ":disabled"), std::string("i2 fs i4"));
    CHECK_EQ(matching(d, "input:enabled"), std::string("i1 i3"));
    CHECK_EQ(matching(d, ":required"), std::string("i1"));
    CHECK_EQ(matching(d, "input:optional"), std::string("i2 i3 i4"));
    CHECK_EQ(matching(d, ":read-write"), std::string("i1 i3"));
    CHECK_EQ(matching(d, "textarea:read-only"), std::string("ta"));
    CHECK_EQ(matching(d, ":link"), std::string("a1"));
    CHECK_EQ(matching(d, ":any-link"), std::string("a1"));
    CHECK_EQ(matching(d, "a:visited"), std::string(""));
    CHECK_EQ(matching(d, ":lang(uk)"), std::string("root body d1 p1 p2 s1 p3 ul l1 l2 l3 l4 l5 f i1 i2 a1 a2 sel o1 o2 fs i3 i4 ta det sum"));
    CHECK_EQ(matching(d, ":lang(en)"), std::string(""));
    CHECK_EQ(matching(d, "details:open"), std::string("det"));
    CHECK_EQ(matching(d, "P.A"), std::string(""));          // classes are case-sensitive
    CHECK_EQ(matching(d, "DIV > P#p1"), std::string("p1")); // type selectors are not
    CHECK_EQ(matching(d, "p:hover"), std::string(""));
    d.byId("p1")->state |= ES_HOVER;
    CHECK_EQ(matching(d, "p:hover, :hover + p"), std::string("p1 p2"));
}

TEST(css_media_queries) {
    MediaEnvironment env;
    env.width = 800;
    env.height = 600;
    auto m = [&](const char* q) { return mediaMatches(parseMediaList(q), env); };
    CHECK(m(""));
    CHECK(m("all"));
    CHECK(m("screen"));
    CHECK(!m("print"));
    CHECK(m("not print"));
    CHECK(m("only screen and (min-width: 800px)"));
    CHECK(!m("screen and (min-width: 801px)"));
    CHECK(m("(max-width: 50em)"));
    CHECK(!m("(max-width: 49em)"));
    CHECK(m("(width: 800px) and (height: 600px)"));
    CHECK(m("(orientation: landscape)"));
    CHECK(!m("(orientation: portrait)"));
    CHECK(m("(min-width: 1000px), (max-height: 700px)"));
    CHECK(m("(width >= 800px)"));
    CHECK(!m("(width > 800px)"));
    CHECK(m("(400px <= width <= 800px)"));
    CHECK(!m("(400px < width < 800px)"));
    CHECK(m("not (width < 600px)"));
    CHECK(m("(min-width: 100px) or (min-width: 10000px)"));
    CHECK(m("((min-width: 100px) and (max-width: 900px)) or (orientation: portrait)"));
    CHECK(m("(prefers-color-scheme: light)"));
    CHECK(!m("(prefers-color-scheme: dark)"));
    CHECK(m("(prefers-reduced-motion: no-preference)"));
    CHECK(!m("(prefers-reduced-motion)"));
    CHECK(m("(min-aspect-ratio: 4/3)"));
    CHECK(!m("(min-aspect-ratio: 16/9)"));
    CHECK(m("(hover: hover) and (pointer: fine)"));
    CHECK(!m("(unknown-feature: 1)"));
    CHECK(!m("screen and (unknown)"));
    CHECK(!m("nonsense and and"));
    CHECK(m("nonsense and and, screen"));
    CHECK(!m("tv"));
    CHECK(m("(min-resolution: 1dppx)"));
    CHECK(!m("(-webkit-min-device-pixel-ratio: 2)"));
    env.dark = true;
    env.reducedMotion = true;
    CHECK(m("(prefers-color-scheme: dark)"));
    CHECK(m("(prefers-reduced-motion: reduce)"));
    env.print = true;
    CHECK(m("print"));
    CHECK(!m("screen"));
}

TEST(css_colors) {
    auto c = [](const char* text) {
        Color col;
        if (!parseColor(text, &col)) return std::string("invalid");
        if (col.current) return std::string("current");
        char buf[16];
        snprintf(buf, sizeof buf, "%08x", col.argb);
        return std::string(buf);
    };
    CHECK_EQ(c("red"), std::string("ffff0000"));
    CHECK_EQ(c("RebeccaPurple"), std::string("ff663399"));
    CHECK_EQ(c("transparent"), std::string("00000000"));
    CHECK_EQ(c("currentColor"), std::string("current"));
    CHECK_EQ(c("#abc"), std::string("ffaabbcc"));
    CHECK_EQ(c("#abcd"), std::string("ddaabbcc"));
    CHECK_EQ(c("#A1B2C3"), std::string("ffa1b2c3"));
    CHECK_EQ(c("#a1b2c380"), std::string("80a1b2c3"));
    CHECK_EQ(c("#ab"), std::string("invalid"));
    CHECK_EQ(c("rgb(255, 0, 128)"), std::string("ffff0080"));
    CHECK_EQ(c("rgb(100%, 0%, 50%)"), std::string("ffff0080"));
    CHECK_EQ(c("rgba(0, 0, 0, 0.5)"), std::string("80000000"));
    CHECK_EQ(c("rgb(0 128 255 / 50%)"), std::string("800080ff"));
    CHECK_EQ(c("rgb(300, -5, 0)"), std::string("ffff0000"));
    CHECK_EQ(c("hsl(120, 100%, 50%)"), std::string("ff00ff00"));
    CHECK_EQ(c("hsl(240deg 100% 50% / 0.25)"), std::string("400000ff"));
    CHECK_EQ(c("hsla(0, 0%, 50%, 1)"), std::string("ff808080"));
    CHECK_EQ(c("hsl(0.5turn 100% 50%)"), std::string("ff00ffff"));
    CHECK_EQ(c("hwb(0 0% 0%)"), std::string("ffff0000"));
    CHECK_EQ(c("hwb(120 20% 20%)"), std::string("ff33cc33"));
    CHECK_EQ(c("oklch(100% 0 0)"), std::string("ffffffff"));
    CHECK_EQ(c("oklab(0 0 0)"), std::string("ff000000"));
    CHECK_EQ(c("oklch(62.8% 0.2577 29.23)"), std::string("ffff0000"));
    CHECK_EQ(c("lab(100 0 0)"), std::string("ffffffff"));
    CHECK_EQ(c("color(srgb 1 0.5 0)"), std::string("ffff8000"));
    CHECK_EQ(c("color-mix(in srgb, red, blue)"), std::string("ff800080"));
    CHECK_EQ(c("color-mix(in srgb, white 25%, black)"), std::string("ff404040"));
    CHECK_EQ(c("rgb(1, 2)"), std::string("invalid"));
    CHECK_EQ(c("notacolor"), std::string("invalid"));
    CHECK_EQ(c("ff0000"), std::string("invalid"));
    Color q;
    CHECK(parseColor("ff0000", &q, true) && q.argb == 0xffff0000);
    CHECK(parseLegacyColor("#f00", &q) && q.argb == 0xffff0000);
    CHECK(parseLegacyColor("chucknorris", &q) && q.argb == 0xffc00000);
    CHECK(parseLegacyColor("red", &q) && q.argb == 0xffff0000);
    CHECK(parseLegacyColor("ffcc00", &q) && q.argb == 0xffffcc00);
    CHECK(parseLegacyColor("#12345", &q) && q.argb == 0xff123450);
}

TEST(css_cascade_basics) {
    StyledDoc d(R"(<!DOCTYPE html><style>
:root { --gap: 12px; --accent: #0b6e84; --pad: calc(var(--gap) * 2); font-size: 20px }
body { color: rgb(10, 20, 30); margin: 0 }
#a { color: red; margin: 1em 2em; padding: var(--pad) var(--gap, 99px) }
div#a.x { color: blue !important }
.x { color: green !important; width: calc(100% - 4rem); border: 2px solid; }
#a { width: 50% }
#b { color: var(--accent); font-size: 1.5em; margin-left: var(--missing, 7px); line-height: 1.5;
     border-top: thick dashed currentColor; min-width: min(50vw, 300px); height: clamp(10px, 5em, 200px) }
#c { font: italic bold 12px/30px Georgia, serif; all: unset; color: var(--undefined); display: block }
#d { --gap: 5px; margin-top: var(--gap); width: var(--pad); background: url(img/a.png) no-repeat center / cover, linear-gradient(red, blue) }
@media (max-width: 500px) { #b { color: yellow } }
@media (min-width: 700px) { #e { display: flex; gap: 10px 20px; flex: 2 1 30% } }
@supports (display: grid) and (not (display: nonsense)) { #e { opacity: .5 } }
@supports (display: nonsense) { #e { opacity: .1 } }
#e { z-index: 5; position: relative; transform: translate(10px, 50%) rotate(45deg); box-shadow: 0 1px 2px #0003, inset 0 0 0 1em red }
#f { inset: 1px 2px; position: absolute; display: inline; float: left; font-weight: bolder; text-decoration: underline wavy red }
p { color: inherit !important; margin: 0 auto }
#g { display: inline; color: purple; }
#h { border-radius: 50% 4px; overflow: hidden auto; grid-template-columns: repeat(3, 1fr) minmax(100px, auto); grid-area: 1 / 2 / span 2 / -1 }
</style>
<body><div id=a class=x style="margin-left: 3px">a<p id=g>g</p></div><div id=b>b<span id=f>f</span></div>
<div id=c>c</div><div id=d>d</div><div id=e>e</div><div id=h>h</div></body>)", 800, 600);
    const ComputedStyle& a = d.style("a");
    CHECK_EQ(a.color.argb, 0xff0000ffu);                // !important with higher specificity wins
    CHECK_NEAR(a.margin[0].v, 20, 0.01);                // 1em of the 20px root size
    CHECK_NEAR(a.margin[1].v, 40, 0.01);
    CHECK_NEAR(a.margin[3].v, 3, 0.01);                 // style attribute
    CHECK_NEAR(a.padding[0].v, 24, 0.01);               // var() inside calc() inside var()
    CHECK_NEAR(a.padding[1].v, 12, 0.01);
    CHECK(a.width.kind == Length::Percent && a.width.v == 50);     // id beats class
    CHECK_NEAR(a.usedBorder(0), 2, 0.01);
    CHECK_EQ(a.borderColor[0].argb, 0xff0000ffu);       // currentColor follows the computed colour
    const ComputedStyle& b = d.style("b");
    CHECK_EQ(b.color.argb, 0xff0b6e84u);
    CHECK_NEAR(b.fontSize, 30, 0.01);
    CHECK_NEAR(b.margin[3].v, 7, 0.01);                 // fallback
    CHECK(b.lineHeight.kind == Length::None && b.lineHeight.v == 1.5f);
    CHECK(b.borderStyle[0] == BorderStyle::Dashed);
    CHECK_NEAR(b.usedBorder(0), 5, 0.01);
    CHECK_NEAR(b.usedBorder(1), 0, 0.01);
    CHECK_NEAR(b.minWidth.v, 300, 0.01);                // min(400px, 300px)
    CHECK_NEAR(b.height.v, 150, 0.01);                  // clamp(10px, 5 * 30px, 200px)
    const ComputedStyle& c = d.style("c");
    CHECK(!c.italic);                                   // all: unset after the font shorthand
    CHECK_EQ(c.fontWeight, 400);
    CHECK_NEAR(c.fontSize, 20, 0.01);
    CHECK_EQ(c.color.argb, 0xff0a141eu);                // invalid at computed value time: inherited
    CHECK(c.display == Display::Block);
    const ComputedStyle& dd = d.style("d");
    CHECK_NEAR(dd.margin[0].v, 5, 0.01);
    CHECK_NEAR(dd.width.v, 24, 0.01);                   // --pad was computed on the root with --gap: 12px
    CHECK(dd.background != nullptr);
    if (dd.background) {
        std::vector<BgLayer> layers = dd.background->value.layers();
        CHECK_EQ(layers.size(), size_t(2));
        if (layers.size() == 2) {
            CHECK_EQ(layers[0].image.url, std::string("http://test/img/a.png"));
            CHECK(layers[0].size.kind == BgSize::Cover);
            CHECK(layers[0].repeatX == BgRepeat::NoRepeat);
            CHECK(layers[0].x.kind == Length::Percent && layers[0].x.v == 50);
            CHECK(layers[1].image.kind == BgImage::GradientImage);
            CHECK(layers[1].repeatX == BgRepeat::Repeat);
        }
    }
    const ComputedStyle& e = d.style("e");
    CHECK(e.display == Display::Flex);
    CHECK_NEAR(e.rowGap.v, 10, 0.01);
    CHECK_NEAR(e.columnGap.v, 20, 0.01);
    CHECK_NEAR(e.flexGrow, 2, 0.01);
    CHECK(e.flexBasis.kind == Length::Percent && e.flexBasis.v == 30);
    CHECK_NEAR(e.opacity, 0.5, 0.001);
    CHECK(!e.zAuto && e.zIndex == 5);
    CHECK(e.transform && e.transform->value.size() == 2);
    CHECK(e.boxShadow && e.boxShadow->value.size() == 2);
    if (e.boxShadow && e.boxShadow->value.size() == 2) {
        CHECK(e.boxShadow->value[1].inset);
        CHECK_NEAR(e.boxShadow->value[1].spread, 20, 0.01);     // 1em resolved for this element
        CHECK_EQ(e.boxShadow->value[0].color.argb, 0x33000000u);
    }
    const ComputedStyle& f = d.style("f");
    CHECK(f.display == Display::Block);                 // absolutely positioned boxes are blocks
    CHECK(f.floating == Float::None);
    CHECK_NEAR(f.top.v, 1, 0.01);
    CHECK_NEAR(f.left.v, 2, 0.01);
    CHECK_EQ(f.fontWeight, 700);
    CHECK_EQ(f.textDecoration, TD_UNDERLINE);
    CHECK(f.textDecorationStyle == DecorationStyle::Wavy);
    CHECK_EQ(f.textDecorationColor.argb, 0xffff0000u);
    const ComputedStyle& g = d.style("g");
    CHECK_EQ(g.color.argb, 0xff0000ffu);                // inherit !important beats the id rule
    CHECK(g.margin[1].isAuto());
    const ComputedStyle& h = d.style("h");
    CHECK(h.radius[0].kind == Length::Percent && h.radius[1].v == 4);
    CHECK(h.overflowX == Overflow::Hidden && h.overflowY == Overflow::Auto);
    CHECK_EQ(h.gridStyle().columns.tracks.size(), size_t(4));
    CHECK(h.gridStyle().rowEnd.kind == GridLine::Span && h.gridStyle().rowEnd.value == 2);
    CHECK(h.gridStyle().columnEnd.kind == GridLine::Line && h.gridStyle().columnEnd.value == -1);
    // percentages inside calc() survive until layout
    CHECK(d.style("a").width.kind == Length::Percent);
    StyledDoc narrow("<style>@media (max-width: 500px) { #b { color: yellow } } #c { width: calc(100% - 4rem) }"
                     "</style><p id=b>x<p id=c>", 400, 600);
    CHECK_EQ(narrow.style("b").color.argb, 0xffffff00u);
    CHECK(narrow.style("c").width.kind == Length::Calc);
    CHECK_NEAR(narrow.engine->resolve(narrow.style("c").width, 500), 500 - 64, 0.01);
}

TEST(css_presentational_attributes) {
    StyledDoc d(R"(<body bgcolor="#ffeedd" text=navy marginwidth=20>
<table id=t width=80% border=2 cellpadding=5 cellspacing=3 bgcolor=silver align=center><tr id=r valign=top>
<td id=c width=100 align=right nowrap>x</td></tr></table>
<font id=f color=#f00 size=5 face="Courier New">f</font><font id=f2 size=+2>g</font>
<img id=i width=40 height=30 align=left hspace=4><hr id=h size=5 width=50% noshade>
<center id=ce><p id=p align=justify>p</p></center><ol id=o type=A><li id=l>x</ol><br id=br clear=all>
</body>)");
    CHECK_EQ(d.style("t").width.v, 80.f);
    CHECK(d.style("t").width.kind == Length::Percent);
    CHECK_NEAR(d.style("t").usedBorder(0), 2, 0.01);
    CHECK_NEAR(d.style("t").borderSpacingX, 3, 0.01);
    CHECK(d.style("t").margin[1].isAuto() && d.style("t").margin[3].isAuto());
    CHECK_EQ(d.style("t").backgroundColor.argb, 0xffc0c0c0u);
    CHECK_NEAR(d.style("c").padding[0].v, 5, 0.01);
    CHECK_NEAR(d.style("c").usedBorder(0), 1, 0.01);
    CHECK_NEAR(d.style("c").width.v, 100, 0.01);
    CHECK(d.style("c").whiteSpace == WhiteSpace::Nowrap);
    CHECK(d.style("c").verticalAlign == VAlign::Top);       // inherited from the row
    CHECK(d.style("c").textAlign == TextAlign::BlockRight);
    CHECK_EQ(d.style("f").color.argb, 0xffff0000u);
    CHECK_NEAR(d.style("f").fontSize, 24, 0.01);
    CHECK(d.style("f").fontFamily == FontFamily::Mono);
    CHECK_NEAR(d.style("f2").fontSize, 24, 0.01);
    CHECK(d.style("i").floating == Float::Left);
    CHECK_NEAR(d.style("i").width.v, 40, 0.01);
    CHECK_NEAR(d.style("i").margin[1].v, 4, 0.01);
    CHECK(d.style("h").width.kind == Length::Percent);
    CHECK(d.style("ce").textAlign == TextAlign::BlockCenter);
    CHECK(d.style("p").textAlign == TextAlign::Justify);
    CHECK(d.style("o").listStyleType == ListType::UpperAlpha);
    CHECK(d.style("br").clear == Clear::Both);
    Element* body = d.doc.body();
    CHECK(body && styleOf(body)->backgroundColor.argb == 0xffffeeddu);
    CHECK(body && styleOf(body)->color.argb == 0xff000080u);
    CHECK(body && styleOf(body)->margin[3].v == 20);
}

TEST(css_state_and_pseudo_elements) {
    StyledDoc d(R"(<style>a:hover { color: red } a { color: blue } .box:hover .child { width: 10px }
q::before { content: "<<" } #p::after { content: counter(x) " - " attr(title); color: green }
#p::before { content: none } li::marker { color: red }</style>
<a id=a href=#>x</a><div class=box id=box><span class=child id=child>c</span></div><p id=p title=T>p</p>
<q id=q>quote</q><ul><li id=li>x</ul>)");
    Element* a = d.byId("a");
    CHECK_EQ(d.style("a").color.argb, 0xff0000ffu);
    CHECK(d.engine->stateMatters(a, ES_HOVER));
    CHECK(d.engine->stateMatters(d.byId("box"), ES_HOVER));
    CHECK(!d.engine->stateMatters(d.byId("p"), ES_HOVER));
    CHECK(!d.engine->stateMatters(a, ES_FOCUS));
    a->state |= ES_HOVER;
    CHECK_EQ(d.engine->restyleSubtree(a), 1);           // repaint only
    CHECK_EQ(d.style("a").color.argb, 0xffff0000u);
    d.byId("box")->state |= ES_HOVER;
    CHECK_EQ(d.engine->restyleSubtree(d.byId("box")), int(PF_LAYOUT));
    CHECK_EQ(d.engine->restyleSubtree(d.byId("box")), 0);   // nothing changed the second time
    ElementStyle* p = styleData(d.byId("p"));
    CHECK(p->after != nullptr && p->before == nullptr);
    if (p->after) {
        CHECK_EQ(p->after->content->value.size(), size_t(3));
        CHECK_EQ(p->after->color.argb, 0xff008000u);
    }
    CHECK(styleData(d.byId("q"))->before != nullptr && styleData(d.byId("q"))->after != nullptr);
    CHECK(styleData(d.byId("li"))->marker != nullptr);
}

TEST(css_inline_paint_without_reflow) {
    StyledDoc d("<style>#card { width: 140px; opacity: .75 }</style><div id=card></div>");
    auto* card = d.byId("card");
    const auto* previous = styleOf(card);
    card->setAttr("style", "opacity: .25; background-color: #8273ab");
    CHECK(d.engine->refreshPaintAttribute(card));
    CHECK(styleOf(card) == previous);
    CHECK_NEAR(d.style("card").opacity, .25, .001);
    CHECK_EQ(d.style("card").backgroundColor.argb, 0xff8273abu);
    card->removeAttr("style");
    CHECK(d.engine->refreshPaintAttribute(card));
    CHECK_NEAR(d.style("card").opacity, .75, .001);
    card->setAttr("style", "width: 350px");
    CHECK(!d.engine->refreshPaintAttribute(card));

    StyledDoc dependent("<style>[style] + p { width: 20px }</style><div id=item></div><p>Text</p>");
    auto* item = dependent.byId("item");
    item->setAttr("style", "opacity: .1");
    CHECK(!dependent.engine->refreshPaintAttribute(item));

    StyledDoc nested("<div id=outer><span style='opacity: inherit'>Child</span></div>");
    auto* outer = nested.byId("outer");
    outer->setAttr("style", "opacity: .3");
    CHECK(!nested.engine->refreshPaintAttribute(outer));
}

TEST(css_hostile_input) {
    // Unbalanced and deeply nested constructs must not crash or hang.
    std::string deep;
    for (int i = 0; i < 5000; i++) deep += "calc((";
    StyledDoc d1("<style>#a { color: red } #a { width: " + deep + " }</style><p id=a>");
    CHECK_EQ(d1.style("a").color.argb, 0xffff0000u);
    std::string nested;
    for (int i = 0; i < 3000; i++) nested += "@media screen {";
    nested += "p { color: red }";
    StyledDoc d2("<style>" + nested + "</style><p id=a>");
    CHECK(d2.byId("a") != nullptr);
    std::string sel = "#a";
    for (int i = 0; i < 3000; i++) sel = ":not(" + sel + ")";
    StyledDoc d3("<style>" + sel + " { color: red } p:is(:is(:is(:is(:is(:is(:is(:is(:is(:is(:is(p))))))))))) {}"
                 "</style><p id=a>");
    CHECK(d3.byId("a") != nullptr);
    std::string vars = "<style>:root {";
    for (int i = 0; i < 200; i++)
        vars += "--v" + std::to_string(i) + ": var(--v" + std::to_string(i + 1) + ") var(--v" + std::to_string(i + 1) + ");";
    vars += "--v200: x; --loop: var(--loop); } #a { color: var(--v0); width: var(--loop); height: 5px }</style><p id=a>";
    StyledDoc d4(vars);
    CHECK_NEAR(d4.style("a").height.v, 5, 0.01);
    StyledDoc d5("<style>a{b:c;{}}}}{{{ @x @media ( { p { color: red } ] ) #a { color: blue } "
                 "@import; @import url(; p:nth-child( { } p{color:rgb(}</style><p id=a style='color: ); width: 7px;;;:'>");
    CHECK_NEAR(d5.style("a").width.v, 7, 0.01);
    std::string many;
    for (int i = 0; i < 20000; i++) many += ".c" + std::to_string(i % 50) + " > p + p ~ div span, ";
    many += "p { color: red }";
    StyledDoc d6("<style>" + many + "</style><p id=a>");
    CHECK_EQ(d6.style("a").color.argb, 0xffff0000u);
}
