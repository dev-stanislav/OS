// Helpers shared by the lib/web tests.
#pragma once

#include <memory>

#include "html.h"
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
