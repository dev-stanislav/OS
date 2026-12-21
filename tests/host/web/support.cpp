#include "support.h"

#include <cstdlib>

#include "util.h"

namespace {

const JsonValue kNull{};

struct JsonParser {
    std::string_view s;
    size_t i = 0;
    int depth = 0;
    void space() { while (i < s.size() && web::isSpace(s[i])) i++; }
    bool value(JsonValue* out) {
        space();
        if (i >= s.size() || ++depth > 64) return false;
        bool ok = false;
        char c = s[i];
        if (c == '{') {
            out->type = JsonValue::Object;
            i++;
            space();
            ok = true;
            if (i < s.size() && s[i] == '}') { i++; depth--; return true; }
            while (ok) {
                JsonValue key, v;
                space();
                ok = string(&key.string);
                space();
                ok = ok && i < s.size() && s[i++] == ':' && value(&v);
                if (ok) {
                    out->keys.push_back(key.string);
                    out->items.push_back(std::move(v));
                }
                space();
                if (ok && i < s.size() && s[i] == ',') { i++; continue; }
                ok = ok && i < s.size() && s[i++] == '}';
                break;
            }
        } else if (c == '[') {
            out->type = JsonValue::Array;
            i++;
            space();
            ok = true;
            if (i < s.size() && s[i] == ']') { i++; depth--; return true; }
            while (ok) {
                JsonValue v;
                ok = value(&v);
                if (ok) out->items.push_back(std::move(v));
                space();
                if (ok && i < s.size() && s[i] == ',') { i++; continue; }
                ok = ok && i < s.size() && s[i++] == ']';
                break;
            }
        } else if (c == '"') {
            out->type = JsonValue::String;
            ok = string(&out->string);
        } else if (s.compare(i, 4, "true") == 0) {
            out->type = JsonValue::Bool, out->number = 1, i += 4, ok = true;
        } else if (s.compare(i, 5, "false") == 0) {
            out->type = JsonValue::Bool, i += 5, ok = true;
        } else if (s.compare(i, 4, "null") == 0) {
            i += 4, ok = true;
        } else {
            size_t used = web::parseNumber(s.substr(i), &out->number);
            out->type = JsonValue::Number;
            i += used;
            ok = used > 0;
        }
        depth--;
        return ok;
    }
    bool string(std::string* out) {
        if (i >= s.size() || s[i] != '"') return false;
        for (i++; i < s.size() && s[i] != '"'; i++) {
            if (s[i] != '\\') { *out += s[i]; continue; }
            if (++i >= s.size()) return false;
            switch (s[i]) {
            case 'n': *out += '\n'; break;
            case 't': *out += '\t'; break;
            case 'r': *out += '\r'; break;
            case 'b': *out += '\b'; break;
            case 'f': *out += '\f'; break;
            case 'u': {
                if (i + 4 >= s.size()) return false;
                uint32_t cp = uint32_t(strtoul(std::string(s.substr(i + 1, 4)).c_str(), nullptr, 16));
                i += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < s.size() && s[i + 1] == '\\' && s[i + 2] == 'u') {
                    uint32_t lo = uint32_t(strtoul(std::string(s.substr(i + 3, 4)).c_str(), nullptr, 16));
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i += 6;
                }
                web::appendUtf8(*out, cp);
                break;
            }
            default: *out += s[i];
            }
        }
        return i < s.size() && s[i++] == '"';
    }
};

}  // namespace

const JsonValue& JsonValue::operator[](std::string_view key) const {
    for (size_t i = 0; i < keys.size(); i++)
        if (keys[i] == key) return items[i];
    return kNull;
}
const JsonValue& JsonValue::operator[](size_t index) const { return index < items.size() ? items[index] : kNull; }
bool JsonValue::has(std::string_view key) const {
    for (const std::string& k : keys)
        if (k == key) return true;
    return false;
}

bool parseJson(std::string_view text, JsonValue* out) {
    JsonParser p{text};
    if (!p.value(out)) return false;
    p.space();
    return p.i == text.size();
}
