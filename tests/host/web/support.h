// Helpers shared by the lib/web tests.
#pragma once

#include <memory>

#include "html.h"
#include "layout.h"
#include "style.h"
#include "test.h"

// A parsed document with the styles of its <style> elements applied.
struct StyledDoc {
    web::Document doc;
    std::unique_ptr<web::StyleEngine> engine;

    explicit StyledDoc(std::string_view html, float width = 800, float height = 600, bool dark = false) {
        web::parseHtml(&doc, html);
        engine = std::make_unique<web::StyleEngine>(&doc);
        web::MediaEnvironment env;
        env.width = width;
        env.height = height;
        env.dark = dark;
        engine->setEnvironment(env);
        for (web::Node* n = doc.firstChild; n; n = n->nextInOrder())
            if (n->isElement() && static_cast<web::Element*>(n)->is(web::T_style))
                engine->addSheet(web::parseStylesheet(n->textContent(), engine->parseContext("http://test/")));
        engine->rebuild();
        engine->resolveAll();
    }
    web::Element* byId(std::string_view id) { return doc.getElementById(id); }
    const web::ComputedStyle& style(std::string_view id) {
        static web::ComputedStyle empty;
        web::Element* e = byId(id);
        if (!e || !e->extra) {
            printf("    no element #%s\n", std::string(id).c_str());
            g_failures++;
            return empty;
        }
        return *web::styleOf(e);
    }
};

// A styled document with its box tree laid out for a viewport.
struct LaidOutDoc : StyledDoc {
    web::LayoutHost host;
    std::unique_ptr<web::LayoutTree> tree;

    explicit LaidOutDoc(std::string_view html, float width = 800, float height = 600)
        : StyledDoc(html, width, height) {
        web::FontCache::setDirectory("assets/dist/Fonts");
        tree = std::make_unique<web::LayoutTree>(engine.get(), &host);
        tree->build();
        tree->layout(width, height);
    }
    // "x y w h" of an element, rounded to two decimals.
    std::string rect(std::string_view id) {
        float x, y, w, h;
        web::Element* e = byId(id);
        if (!e || !tree->elementRect(e, &x, &y, &w, &h)) return "none";
        char buf[96];
        snprintf(buf, sizeof buf, "%g %g %g %g", round2(x), round2(y), round2(w), round2(h));
        return buf;
    }
    static double round2(float v) { return double(long(v * 100 + (v < 0 ? -0.5 : 0.5))) / 100; }
};

// A minimal JSON reader for the stored reference data (objects, arrays,
// strings, numbers, booleans, null).
struct JsonValue {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    double number = 0;
    std::string string;
    std::vector<JsonValue> items;
    std::vector<std::string> keys;      // of an object; values are in `items`
    const JsonValue& operator[](std::string_view key) const;
    const JsonValue& operator[](size_t index) const;
    bool has(std::string_view key) const;
};
bool parseJson(std::string_view text, JsonValue* out);
