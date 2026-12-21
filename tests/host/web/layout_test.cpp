// Layout tests with hand-checked numbers (fonts do not matter here), and the
// comparison with rectangles measured in Chromium (data/layout/*.json).
#include "support.h"

using namespace web;

TEST(layout_block_basics) {
    LaidOutDoc d(R"(<!DOCTYPE html><style>
body { margin: 10px } div { box-sizing: content-box }
#a { width: 200px; height: 50px; padding: 5px 10px; border: 2px solid; margin: 20px 0 30px 40px }
#b { height: 40px; margin-top: 50px }
#c { width: 50%; height: 10px; margin: 0 auto }
#d { height: 30px; margin: 15px 0 } #e { margin: 25px 0 } #f { height: 20px; margin: 5px 0 }
#g { box-sizing: border-box; width: 300px; padding: 10px; border: 5px solid; height: 60px; max-width: 250px; min-height: 80px }
</style><body><div id=a></div><div id=b></div><div id=c></div>
<div id=wrap><div id=d></div><div id=e></div><div id=f></div></div><div id=g></div></body>)");
    CHECK_EQ(d.rect("a"), std::string("50 20 224 64"));
    CHECK_EQ(d.rect("b"), std::string("10 134 780 40"));     // margins 30 and 50 collapse to 50
    CHECK_EQ(d.rect("c"), std::string("205 174 390 10"));
    // #wrap has no border: the 15px margin of #d collapses through it
    CHECK_EQ(d.rect("wrap"), std::string("10 199 780 75"));
    CHECK_EQ(d.rect("d"), std::string("10 199 780 30"));
    CHECK_EQ(d.rect("e"), std::string("10 254 780 0"));      // empty: 15, 25, 25 and 5 collapse to 25
    CHECK_EQ(d.rect("f"), std::string("10 254 780 20"));
    CHECK_EQ(d.rect("g"), std::string("10 279 250 80"));
}

#include <dirent.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

// Compares the rectangles of all elements with an id with those measured in
// Chromium.  WEB_PAGE=name restricts the run to one page; WEB_TOLERANCE
// overrides the allowed difference in pixels.
TEST(layout_reference) {
    std::vector<std::string> names;
    if (DIR* dir = opendir("tests/host/web/layout")) {
        while (dirent* entry = readdir(dir)) {
            std::string name = entry->d_name;
            if (name.size() > 5 && name.substr(name.size() - 5) == ".html") names.push_back(name.substr(0, name.size() - 5));
        }
        closedir(dir);
    }
    std::sort(names.begin(), names.end());
    const char* only = getenv("WEB_PAGE");
    double tolerance = getenv("WEB_TOLERANCE") ? atof(getenv("WEB_TOLERANCE")) : 1.0;
    size_t total = 0, bad = 0;
    for (const std::string& name : names) {
        if (only && name != only) continue;
        bool ok1, ok2;
        std::string html = readFile("tests/host/web/layout/" + name + ".html", &ok1);
        std::string json = readFile("tests/host/web/data/layout/" + name + ".json", &ok2);
        JsonValue ref;
        if (!ok1 || !ok2 || !parseJson(json, &ref)) {
            printf("    %s: missing or unreadable reference\n", name.c_str());
            g_failures++;
            continue;
        }
        float width = float(ref["width"].number);
        LaidOutDoc d(html, width, 600);
        const JsonValue& rects = ref["rects"];
        size_t pageBad = 0;
        for (size_t i = 0; i < rects.keys.size(); i++) {
            const std::string& id = rects.keys[i];
            const JsonValue& r = rects.items[i];
            float x = 0, y = 0, w = 0, h = 0;
            Element* e = d.byId(id);
            bool have = e && d.tree->elementRect(e, &x, &y, &w, &h);
            double want[4] = {r[0].number, r[1].number, r[2].number, r[3].number};
            double got[4] = {x, y, w, h};
            bool hidden = want[2] == 0 && want[3] == 0;     // display: none in Chromium
            bool match = have || hidden;
            for (int k = 0; k < 4 && have && !hidden; k++) match = match && std::fabs(want[k] - got[k]) <= tolerance;
            total++;
            if (match) continue;
            pageBad++;
            bad++;
            if (g_verbose || only)
                printf("    %s #%s: expected %g %g %g %g, got %g %g %g %g\n", name.c_str(), id.c_str(), want[0],
                       want[1], want[2], want[3], got[0], got[1], got[2], got[3]);
        }
        if (pageBad) printf("    %s: %zu of %zu rectangles differ\n", name.c_str(), pageBad, rects.keys.size());
    }
    if (g_verbose) printf("    %zu rectangles compared, %zu differ\n", total, bad);
    CHECK_EQ(bad, size_t(0));
    if (!only) CHECK(total > 0);
}
