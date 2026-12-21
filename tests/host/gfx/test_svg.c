/* The SVG subset: structure, styles, paints, transforms, robustness. */
#include "test.h"

static gfx_surface *render(const char *text, int w, int h, gfx_color current)
{
    gfx_svg *svg = gfx_svg_parse(text, strlen(text));
    gfx_surface *s = gfx_surface_create(w, h);
    gfx_canvas c;
    if (!svg) {
        test_fail(__FILE__, __LINE__, "does not parse: %.60s", text);
        return s;
    }
    gfx_canvas_init(&c, s);
    gfx_svg_draw(&c, svg, gfx_rectf_make(0, 0, (float)w, (float)h), current);
    gfx_canvas_finish(&c);
    gfx_svg_destroy(svg);
    return s;
}

#define SVG(body) "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>" body "</svg>"

TEST(svg_basic_shapes)
{
    gfx_surface *s = render(SVG("<rect x='2' y='3' width='5' height='4' fill='#123456'/>"), 20, 20, 0);
    for (int y = 0; y < 20; y++)
        for (int x = 0; x < 20; x++)
            CHECK_EQ(px_at(s, x, y), x >= 2 && x < 7 && y >= 3 && y < 7 ? 0xff123456u : 0u);
    gfx_surface_destroy(s);
    /* scaled into the target, default fill black */
    s = render(SVG("<rect x='2' y='3' width='5' height='4'/>"), 40, 40, 0);
    CHECK_NEAR(test_alpha_area(s), 80, 0.001);
    CHECK_EQ(px_at(s, 4, 6), 0xff000000);
    CHECK_EQ(px_at(s, 13, 13), 0xff000000);
    CHECK_EQ(px_at(s, 14, 13), 0);
    gfx_surface_destroy(s);
    s = render(SVG("<circle cx='10' cy='10' r='6' fill='red'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 36, 0.2);
    CHECK_EQ(px_at(s, 10, 10), 0xffff0000);
    gfx_surface_destroy(s);
    s = render(SVG("<ellipse cx='10' cy='10' rx='8' ry='3' fill='rgb(0, 128, 255)'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 24, 0.2);
    CHECK_EQ(px_at(s, 10, 10), 0xff0080ff);
    gfx_surface_destroy(s);
    s = render(SVG("<polygon points='2,2 12,2 2,12' fill='#0f0'/><polyline points='18 18 18 8 8 18' fill='blue'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 100, 0.2);
    CHECK_EQ(px_at(s, 4, 4), 0xff00ff00);
    CHECK_EQ(px_at(s, 16, 16), 0xff0000ff);
    gfx_surface_destroy(s);
    s = render(SVG("<rect x='2' y='2' width='16' height='16' rx='4' fill='#000'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 256 - (4 - 3.14159265) * 16, 0.2);
    gfx_surface_destroy(s);
    s = render(SVG("<path d='M2 2h16v16h-16z M6 6v8h8v-8z' fill-rule='evenodd' fill='#fff'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 256 - 64, 0.001);
    CHECK_EQ(px_at(s, 10, 10), 0);
    gfx_surface_destroy(s);
    /* a path with a syntax error is drawn up to the error */
    s = render(SVG("<path d='M2 2h16v16h-16z M6 6 L banana' fill='#fff'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 256, 0.001);
    gfx_surface_destroy(s);
}

TEST(svg_strokes)
{
    gfx_surface *s = render(SVG("<line x1='4' y1='10' x2='16' y2='10' stroke='#f00' stroke-width='4'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 48, 0.001);
    CHECK_EQ(px_at(s, 4, 8), 0xffff0000);
    gfx_surface_destroy(s);
    s = render(SVG("<line x1='4' y1='10' x2='16' y2='10' stroke='#f00' stroke-width='4' stroke-linecap='square'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 64, 0.001);
    gfx_surface_destroy(s);
    s = render(SVG("<path d='M4 10H16' style='stroke:#f00;stroke-width:4;stroke-linecap:round'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 48 + 3.14159265 * 4, 0.1);
    gfx_surface_destroy(s);
    /* fill and stroke together; fill none */
    s = render(SVG("<rect x='4' y='4' width='12' height='12' fill='#00f' stroke='#f00' stroke-width='2'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 196, 0.001);
    CHECK_EQ(px_at(s, 3, 3), 0xffff0000);
    CHECK_EQ(px_at(s, 10, 10), 0xff0000ff);
    gfx_surface_destroy(s);
    s = render(SVG("<g fill='none' stroke='black'><rect x='4.5' y='4.5' width='11' height='11'/></g>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 144 - 100, 0.001);
    CHECK_EQ(px_at(s, 10, 10), 0);
    gfx_surface_destroy(s);
    /* joins */
    s = render(SVG("<path d='M4 16V4H16' fill='none' stroke='#000' stroke-width='4' stroke-linejoin='round'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 2 * 48 - 4 + 3.14159265, 0.1);
    gfx_surface_destroy(s);
    /* the stroke scales with the transform */
    s = render(SVG("<g transform='scale(2)'><path d='M2 5H8' stroke='#000' stroke-width='2'/></g>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 48, 0.001);
    gfx_surface_destroy(s);
}

TEST(svg_styles)
{
    /* inheritance, style attribute over presentation attribute, currentColor */
    gfx_surface *s = render(SVG("<g fill='#f00'><rect width='5' height='5'/>"
                                "<rect x='5' width='5' height='5' fill='#00f'/>"
                                "<rect x='10' width='5' height='5' fill='#00f' style='fill: #0f0'/>"
                                "<rect x='15' width='5' height='5' fill='currentColor'/></g>"), 20, 20, 0xff112233);
    CHECK_EQ(px_at(s, 2, 2), 0xffff0000);
    CHECK_EQ(px_at(s, 7, 2), 0xff0000ff);
    CHECK_EQ(px_at(s, 12, 2), 0xff00ff00);
    CHECK_EQ(px_at(s, 17, 2), 0xff112233);
    gfx_surface_destroy(s);
    /* colour syntaxes */
    s = render(SVG("<rect width='4' height='4' fill='#abc'/><rect x='4' width='4' height='4' fill='#11223380'/>"
                   "<rect x='8' width='4' height='4' fill='rgb(100%, 0%, 50%)'/>"
                   "<rect x='12' width='4' height='4' fill='rgba(0, 0, 255, 0.5)'/>"
                   "<rect x='16' width='4' height='4' fill='rebeccapurple'/>"
                   "<rect y='4' width='4' height='4' fill='nonsense'/>"
                   "<rect y='8' width='4' height='4' fill='transparent'/>"), 20, 20, 0);
    CHECK_EQ(px_at(s, 1, 1), 0xffaabbcc);
    CHECK_EQ(px_at(s, 5, 1), gfx_premultiply(0x80112233));
    CHECK_EQ(px_at(s, 9, 1), 0xffff0080);
    CHECK_EQ(px_at(s, 13, 1), gfx_premultiply(0x800000ff));
    CHECK_EQ(px_at(s, 17, 1), 0xff663399);
    CHECK_EQ(px_at(s, 1, 5), 0xff000000);               /* unknown colour: the inherited one */
    CHECK_EQ(px_at(s, 1, 9), 0);
    gfx_surface_destroy(s);
    /* opacities multiply; hidden elements are not drawn */
    s = render(SVG("<g opacity='0.5'><rect width='10' height='10' fill='#fff' fill-opacity='0.5'/></g>"
                   "<rect x='10' width='10' height='10' fill='#fff' display='none'/>"
                   "<rect y='10' width='10' height='10' fill='#fff' visibility='hidden'/>"
                   "<g style='display:none'><rect x='10' y='10' width='10' height='10' fill='#fff'/></g>"), 20, 20, 0);
    CHECK_NEAR(px_at(s, 5, 5) >> 24, 64, 1);
    CHECK_NEAR(test_alpha_area(s), 25, 0.5);
    gfx_surface_destroy(s);
    /* the color property feeds currentColor */
    s = render(SVG("<g color='#0f0'><rect width='20' height='20' fill='currentColor'/></g>"), 20, 20, 0xffff0000);
    CHECK_EQ(px_at(s, 5, 5), 0xff00ff00);
    gfx_surface_destroy(s);
}

/* Group opacity applies to the group as a whole: where two children overlap
 * the result is as transparent as elsewhere. */
TEST(svg_group_opacity)
{
    gfx_surface *s = render(SVG("<g opacity='0.5'><rect x='2' y='2' width='10' height='10' fill='#f00'/>"
                                "<rect x='8' y='8' width='10' height='10' fill='#00f'/></g>"), 20, 20, 0);
    CHECK_EQ(px_at(s, 4, 4), gfx_premultiply(0x80ff0000));
    CHECK_EQ(px_at(s, 16, 16), gfx_premultiply(0x800000ff));
    CHECK_EQ(px_at(s, 10, 10), gfx_premultiply(0x800000ff));    /* only the top one shows */
    CHECK_EQ(px_at(s, 0, 0), 0);
    gfx_surface_destroy(s);
    /* fill and stroke of one shape under opacity do not double up either */
    s = render(SVG("<rect x='5' y='5' width='10' height='10' fill='#000' stroke='#000' stroke-width='4' opacity='0.5'/>"), 20, 20, 0);
    CHECK_EQ(px_at(s, 5, 5) >> 24, 128);
    CHECK_EQ(px_at(s, 4, 10) >> 24, 128);
    CHECK_EQ(px_at(s, 10, 10) >> 24, 128);
    gfx_surface_destroy(s);
}

TEST(svg_transforms)
{
    static const struct { const char *transform; int x, y; } cases[] = {
        {"translate(5 7)", 6, 8}, {"translate(5)", 6, 1}, {"scale(3)", 4, 4}, {"scale(2, 4)", 3, 6},
        {"matrix(1 0 0 1 10 3)", 11, 4}, {"rotate(90)", -2, 1}, {"rotate(90 10 10)", 18, 1},
        {"translate(4,4) scale(2)", 7, 7}, {"scale(2) translate(4,4)", 11, 11}, {"skewX(45)", 2, 1}};
    for (int i = 0; i < GFX_COUNT(cases); i++) {
        char doc[400];
        snprintf(doc, sizeof(doc), SVG("<rect x='1' y='1' width='1' height='1' transform='%s' fill='#fff'/>"),
                 cases[i].transform);
        gfx_surface *s = render(doc, 20, 20, 0);
        if (cases[i].x >= 0 && (px_at(s, cases[i].x, cases[i].y) >> 24) < 120)
            test_fail(__FILE__, __LINE__, "%s: nothing at %d,%d", cases[i].transform, cases[i].x, cases[i].y);
        if (cases[i].x < 0) CHECK_NEAR(test_alpha_area(s), 0, 0.001);       /* turned out of view */
        gfx_surface_destroy(s);
    }
    /* nested groups multiply */
    gfx_surface *s = render(SVG("<g transform='translate(10 0)'><g transform='scale(2)'>"
                                "<rect x='1' y='1' width='2' height='2' fill='#fff'/></g></g>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 16, 0.001);
    CHECK_EQ(px_at(s, 12, 2), 0xffffffff);
    CHECK_EQ(px_at(s, 15, 5), 0xffffffff);
    gfx_surface_destroy(s);
}

TEST(svg_viewbox_and_size)
{
    float w, h;
    static const char sized[] = "<svg width='32' height='16' viewBox='0 0 64 32'/>";
    gfx_svg *svg = gfx_svg_parse(sized, sizeof(sized) - 1);
    CHECK(svg != NULL);
    gfx_svg_size(svg, &w, &h);
    CHECK(w == 32 && h == 16);
    gfx_svg_destroy(svg);
    static const char only_box[] = "<svg viewBox='10 20 40 30'><rect x='10' y='20' width='40' height='30'/></svg>";
    svg = gfx_svg_parse(only_box, sizeof(only_box) - 1);
    gfx_svg_size(svg, &w, &h);
    CHECK(w == 40 && h == 30);
    /* aspect ratio is kept and the picture centred: 40 x 30 in 80 x 80 */
    gfx_surface *s = gfx_surface_create(80, 80);
    gfx_canvas c;
    gfx_canvas_init(&c, s);
    gfx_svg_draw(&c, svg, gfx_rectf_make(0, 0, 80, 80), 0);
    CHECK_NEAR(test_alpha_area(s), 80 * 60, 0.001);
    CHECK_EQ(px_at(s, 0, 9), 0);
    CHECK_EQ(px_at(s, 0, 10), 0xff000000);
    CHECK_EQ(px_at(s, 79, 69), 0xff000000);
    CHECK_EQ(px_at(s, 79, 70), 0);
    gfx_clear(s, gfx_rect_make(0, 0, 80, 80), 0);
    gfx_svg_draw(&c, svg, gfx_rectf_make(20, 20, 0, 10), 0);    /* empty target */
    gfx_svg_draw(&c, NULL, gfx_rectf_make(20, 20, 10, 10), 0);
    CHECK_NEAR(test_alpha_area(s), 0, 0);
    gfx_svg_destroy(svg);
    static const char stretch[] = "<svg viewBox='0 0 4 2' preserveAspectRatio='none'><rect width='4' height='2'/></svg>";
    svg = gfx_svg_parse(stretch, sizeof(stretch) - 1);
    gfx_svg_draw(&c, svg, gfx_rectf_make(0, 0, 80, 80), 0);
    CHECK_NEAR(test_alpha_area(s), 6400, 0.001);
    gfx_svg_destroy(svg);
    static const char units[] = "<svg width='1in' height='72pt'/>";
    svg = gfx_svg_parse(units, sizeof(units) - 1);
    gfx_svg_size(svg, &w, &h);
    CHECK_NEAR(w, 96, 1e-3);
    CHECK_NEAR(h, 96, 1e-3);
    gfx_svg_destroy(svg);
    gfx_svg_size(NULL, &w, &h);
    CHECK(w == 0 && h == 0);
    gfx_svg_destroy(NULL);
    gfx_canvas_finish(&c);
    gfx_surface_destroy(s);
}

TEST(svg_gradients)
{
    /* objectBoundingBox: across the shape, wherever it is */
    gfx_surface *s = render(SVG("<defs><linearGradient id='g'><stop offset='0' stop-color='#f00'/>"
                                "<stop offset='1' stop-color='#00f'/></linearGradient></defs>"
                                "<rect x='4' y='2' width='12' height='6' fill='url(#g)'/>"), 200, 200, 0);
    CHECK_NEAR(px_at(s, 41, 50) >> 16 & 255, 253, 3);
    CHECK_NEAR(px_at(s, 158, 50) & 255, 253, 3);
    CHECK_NEAR(px_at(s, 100, 50) >> 16 & 255, 127, 3);
    CHECK_NEAR(px_at(s, 100, 50) & 255, 127, 3);
    CHECK_EQ(px_at(s, 100, 50) >> 8 & 255, 0);
    CHECK_EQ(px_at(s, 30, 50), 0);
    gfx_surface_destroy(s);
    /* userSpaceOnUse with a gradientTransform: vertical after a quarter turn */
    s = render(SVG("<linearGradient id='g' gradientUnits='userSpaceOnUse' x1='0' x2='20' "
                   "gradientTransform='rotate(90)'><stop offset='0%' stop-color='white'/>"
                   "<stop offset='100%' stop-color='black'/></linearGradient>"
                   "<rect width='20' height='20' fill='url(#g)'/>"), 200, 200, 0);
    CHECK_NEAR(px_at(s, 20, 2) & 255, 252, 3);
    CHECK_NEAR(px_at(s, 180, 2) & 255, 252, 3);
    CHECK_NEAR(px_at(s, 100, 100) & 255, 127, 3);
    CHECK_NEAR(px_at(s, 100, 197) & 255, 3, 3);
    gfx_surface_destroy(s);
    /* stops and geometry inherited through href; percentages; stop-opacity; style */
    s = render(SVG("<linearGradient id='base'><stop offset='0' style='stop-color:#0f0'/>"
                   "<stop offset='1' stop-color='#0f0' stop-opacity='0'/></linearGradient>"
                   "<linearGradient id='g' href='#base' x1='0%' y1='0%' x2='0%' y2='100%'/>"
                   "<linearGradient id='h' xlink:href='#g'/>"
                   "<rect width='20' height='20' fill='url(#h)'/>"), 100, 100, 0);
    CHECK_NEAR(px_at(s, 50, 1) >> 24, 252, 3);
    CHECK_NEAR(px_at(s, 50, 50) >> 24, 127, 3);
    CHECK_NEAR(px_at(s, 5, 50) >> 24, 127, 3);
    CHECK_EQ(px_at(s, 50, 50) >> 24, px_at(s, 50, 50) >> 8 & 255);      /* pure green, premultiplied */
    gfx_surface_destroy(s);
    /* radial, default geometry: centre to the middle of the sides */
    s = render(SVG("<radialGradient id='r'><stop offset='0' stop-color='#fff'/>"
                   "<stop offset='1' stop-color='#000'/></radialGradient>"
                   "<rect width='20' height='20' fill='url(#r)'/>"), 100, 100, 0);
    CHECK_NEAR(px_at(s, 50, 50) & 255, 252, 4);
    CHECK_NEAR(px_at(s, 75, 50) & 255, 126, 5);
    CHECK_NEAR(px_at(s, 50, 25) & 255, 126, 5);
    CHECK_EQ(px_at(s, 1, 1), 0xff000000);
    gfx_surface_destroy(s);
    /* focal point: the brightest spot moves */
    s = render(SVG("<radialGradient id='r' fx='0.25' fy='0.5'><stop offset='0' stop-color='#fff'/>"
                   "<stop offset='1' stop-color='#000'/></radialGradient>"
                   "<rect width='20' height='20' fill='url(#r)'/>"), 100, 100, 0);
    CHECK((px_at(s, 25, 50) & 255) > 240);
    CHECK((px_at(s, 50, 50) & 255) < 200);
    gfx_surface_destroy(s);
    /* spread methods */
    s = render(SVG("<linearGradient id='g' x2='0.25' spreadMethod='repeat'><stop offset='0' stop-color='#000'/>"
                   "<stop offset='1' stop-color='#fff'/></linearGradient>"
                   "<linearGradient id='m' href='#g' spreadMethod='reflect'/>"
                   "<rect width='20' height='10' fill='url(#g)'/><rect y='10' width='20' height='10' fill='url(#m)'/>"), 200, 200, 0);
    CHECK((px_at(s, 45, 50) & 255) > 220 && (px_at(s, 55, 50) & 255) < 40);     /* jumps back */
    CHECK((px_at(s, 45, 150) & 255) > 220 && (px_at(s, 55, 150) & 255) > 220);  /* turns round */
    gfx_surface_destroy(s);
    /* missing gradient: the fallback colour, or nothing; a single stop is a colour */
    s = render(SVG("<linearGradient id='one'><stop offset='0.3' stop-color='#abc'/></linearGradient>"
                   "<rect width='5' height='5' fill='url(#nope) #f00'/><rect x='5' width='5' height='5' fill='url(#nope)'/>"
                   "<rect x='10' width='5' height='5' fill='url(#one)'/>"
                   "<rect x='15' width='5' height='5' stroke='url(#one)' fill='none' stroke-width='2'/>"), 20, 20, 0);
    CHECK_EQ(px_at(s, 2, 2), 0xffff0000);
    CHECK_EQ(px_at(s, 7, 2), 0);
    CHECK_EQ(px_at(s, 12, 2), 0xffaabbcc);
    CHECK_EQ(px_at(s, 15, 2), 0xffaabbcc);
    gfx_surface_destroy(s);
    /* many stops */
    char doc[6000] = "<svg viewBox='0 0 100 1'><linearGradient id='g'>";
    for (int i = 0; i <= 40; i++)
        snprintf(doc + strlen(doc), 100, "<stop offset='%g' stop-color='%s'/>", i / 40.0, i & 1 ? "#fff" : "#000");
    strcat(doc, "</linearGradient><rect width='100' height='1' fill='url(#g)'/></svg>");
    s = render(doc, 400, 4, 0);
    /* the colour table has 512 entries: peaks this narrow lose a few percent */
    CHECK((px_at(s, 10, 1) & 255) > 225 && (px_at(s, 20, 1) & 255) < 30 && (px_at(s, 390, 1) & 255) > 225);
    gfx_surface_destroy(s);
}

TEST(svg_use_defs_clip)
{
    gfx_surface *s = render(SVG("<defs><rect id='r' width='4' height='4' fill='#f00'/>"
                                "<g id='pair'><use href='#r'/><use xlink:href='#r' x='6'/></g></defs>"
                                "<use href='#pair' y='2'/><use href='#pair' transform='translate(0 10)'/>"
                                "<use href='#missing'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 64, 0.001);
    CHECK_EQ(px_at(s, 1, 3), 0xffff0000);
    CHECK_EQ(px_at(s, 7, 11), 0xffff0000);
    CHECK_EQ(px_at(s, 1, 1), 0);                        /* definitions are not drawn themselves */
    gfx_surface_destroy(s);
    /* a use that refers to itself, directly or in a circle, ends */
    s = render(SVG("<g id='a'><use href='#b'/><rect width='2' height='2'/></g><g id='b'><use href='#a'/></g>"
                   "<use id='c' href='#c'/>"), 20, 20, 0);
    CHECK(test_alpha_area(s) >= 4);
    gfx_surface_destroy(s);
    s = render(SVG("<clipPath id='c'><circle cx='10' cy='10' r='5'/><rect x='0' y='0' width='3' height='3'/></clipPath>"
                   "<g clip-path='url(#c)'><rect width='20' height='20' fill='#00f'/></g>"
                   "<rect x='15' y='15' width='5' height='5' fill='#0f0' clip-path='url(#none)'/>"), 20, 20, 0);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 25 + 9 + 25, 0.3);
    CHECK_EQ(px_at(s, 10, 10), 0xff0000ff);
    CHECK_EQ(px_at(s, 1, 1), 0xff0000ff);
    CHECK_EQ(px_at(s, 4, 4), 0);
    gfx_surface_destroy(s);
}

TEST(svg_robustness)
{
    static const char *const bad[] = {
        "", "   ", "<", "<svg", "<svg ", "<svg viewBox='0 0 10 10'", "hello", "<html><body/></html>",
        "<?xml version='1.0'?>", "<!-- <svg> -->", "<![CDATA[<svg>]]>", "<!DOCTYPE svg [ <!ENTITY a 'b'> ]"};
    for (int i = 0; i < GFX_COUNT(bad); i++) {
        gfx_svg *svg = gfx_svg_parse(bad[i], strlen(bad[i]));
        if (svg) test_fail(__FILE__, __LINE__, "accepted: %s", bad[i]);
        gfx_svg_destroy(svg);
    }
    CHECK(!gfx_svg_parse(NULL, 5));
    CHECK(!gfx_svg_load("/nonexistent/icon.svg"));
    /* odd but usable documents */
    static const char *const odd[] = {
        ("<?xml version='1.0' encoding='UTF-8'?>\n<!DOCTYPE svg PUBLIC '-//W3C//DTD SVG 1.1//EN' 'x.dtd' [<!ENTITY n 'v'>]>\n"
         "<!-- comment with <tags> --><svg:svg xmlns:svg='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>"
         "<svg:rect width=\"20\" height=\"20\"/></svg:svg>"),
        ("<svg viewBox='0 0 20 20'><title>a &lt; b</title><style>rect{fill:red}</style><text>hi</text>"
         "<rect width='20' height='20'/><unknown><rect width='99' height='99' fill='red'/></unknown></svg>"),
        "<svg viewBox='0 0 20 20'><rect width='20' height='20'></rect><g><g></svg>",
        "<svg viewBox = \"0,0,20,20\" ><rect  width = '20'height='20' / ></svg>",
        "<svg viewBox='0 0 20 20'><rect width='20' height='20' fill='#000' stroke='#000' stroke-width='0' transform='bogus(1)'/>",
        "<svg viewBox='0 0 20 20'></g></g></g><rect width='20' height='20'/></svg>"};
    for (int i = 0; i < GFX_COUNT(odd); i++) {
        gfx_surface *s = render(odd[i], 20, 20, 0);
        if (px_at(s, 10, 10) != 0xff000000) test_fail(__FILE__, __LINE__, "document %d: %08x", i, px_at(s, 10, 10));
        gfx_surface_destroy(s);
    }
    /* nesting far beyond the limit: parsed, the deep part ignored, no stack trouble */
    size_t n = 0;
    char *deep = malloc(200000);
    n += (size_t)sprintf(deep, "<svg viewBox='0 0 20 20'><rect width='20' height='20'/>");
    for (int i = 0; i < 5000; i++) n += (size_t)sprintf(deep + n, "<g opacity='0.99'>");
    n += (size_t)sprintf(deep + n, "<rect width='20' height='20' fill='red'/>");
    for (int i = 0; i < 5000; i++) n += (size_t)sprintf(deep + n, "</g>");
    n += (size_t)sprintf(deep + n, "</svg>");
    gfx_surface *s = render(deep, 20, 20, 0);
    CHECK_EQ(px_at(s, 10, 10), 0xff000000);
    gfx_surface_destroy(s);
    free(deep);
    /* degenerate geometry and values */
    s = render(SVG("<rect width='-5' height='5'/><circle r='0'/><ellipse rx='5'/><line/><polygon points='1'/>"
                   "<path d=''/><path/><rect width='1e40' height='1e40' transform='scale(1e30)'/>"
                   "<rect width='5' height='5' transform='matrix(0 0 0 0 0 0)'/>"
                   "<rect width='5' height='5' opacity='-3'/><g transform='scale(0)'><circle r='5'/></g>"
                   "<linearGradient id='z' x1='5' x2='5' gradientUnits='userSpaceOnUse'><stop stop-color='red'/><stop offset='1'/></linearGradient>"
                   "<rect x='10' y='10' width='5' height='5' fill='url(#z)'/><path d='M0 0L5 5' fill='url(#z)' stroke='url(#z)'/>"), 20, 20, 0);
    CHECK_EQ(px_at(s, 12, 12), 0xff000000);             /* zero length gradient: the last stop */
    gfx_surface_destroy(s);
}
