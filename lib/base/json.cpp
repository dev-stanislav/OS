#include <base/json.h>
#include <base/strings.h>

#include <cmath>
#include <cstdlib>
#include <cstring>

#include "internal.h"

namespace base {
namespace {

constexpr int kMaxDepth = 100;
constexpr size_t kMaxText = 64u << 20;

// Returned for missing members.  Built before main(), because local statics
// are not guarded against threads in MiniOS programs.
const Json nullJson;
const std::string emptyString;

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    bool document(Json* out)
    {
        if (text_.size() > kMaxText) return fail("the text is too large");
        if (!value(out, 0)) return false;
        space();
        return pos_ == text_.size() || fail("unexpected text after the value");
    }
    std::string error() const
    {
        size_t line = 1;
        for (size_t i = 0; i < errorAt_ && i < text_.size(); i++) line += text_[i] == '\n';
        return format("line %zu: %s", line, error_);
    }

private:
    bool fail(const char* why)
    {
        if (!error_) error_ = why, errorAt_ = pos_;
        return false;
    }
    void space()
    {
        while (pos_ < text_.size() && std::strchr(" \t\r\n", text_[pos_]) && text_[pos_]) pos_++;
    }
    bool take(char c)
    {
        if (pos_ >= text_.size() || text_[pos_] != c) return false;
        pos_++;
        return true;
    }
    bool word(std::string_view w)
    {
        if (text_.substr(pos_, w.size()) != w) return fail("unexpected character");
        pos_ += w.size();
        return true;
    }

    bool value(Json* out, int depth)
    {
        space();
        if (pos_ >= text_.size()) return fail("unexpected end of the text");
        switch (text_[pos_]) {
        case '{': return object(out, depth);
        case '[': return array(out, depth);
        case '"': {
            std::string s;
            if (!string(&s)) return false;
            *out = Json(std::move(s));
            return true;
        }
        case 't': *out = Json(true); return word("true");
        case 'f': *out = Json(false); return word("false");
        case 'n': *out = Json(); return word("null");
        default: return number(out);
        }
    }

    bool object(Json* out, int depth)
    {
        if (depth >= kMaxDepth) return fail("nested too deeply");
        pos_++;
        std::vector<Json::Member> members;
        space();
        if (!take('}')) {
            do {
                space();
                members.emplace_back();
                if (pos_ >= text_.size() || text_[pos_] != '"') return fail("expected a member name");
                if (!string(&members.back().first)) return false;
                space();
                if (!take(':')) return fail("expected ':'");
                if (!value(&members.back().second, depth + 1)) return false;
                space();
            } while (take(','));
            if (!take('}')) return fail("expected ',' or '}'");
        }
        *out = Json::object(std::move(members));
        return true;
    }

    bool array(Json* out, int depth)
    {
        if (depth >= kMaxDepth) return fail("nested too deeply");
        pos_++;
        std::vector<Json> items;
        space();
        if (!take(']')) {
            do {
                items.emplace_back();
                if (!value(&items.back(), depth + 1)) return false;
                space();
            } while (take(','));
            if (!take(']')) return fail("expected ',' or ']'");
        }
        *out = Json::array(std::move(items));
        return true;
    }

    bool number(Json* out)
    {
        size_t start = pos_;
        auto digits = [&] {
            size_t first = pos_;
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') pos_++;
            return pos_ - first;
        };
        take('-');
        size_t whole = pos_;
        if (!digits()) return fail(whole == start ? "unexpected character" : "malformed number");
        if (text_[whole] == '0' && pos_ - whole > 1) return fail("malformed number");
        if (take('.') && !digits()) return fail("malformed number");
        if (take('e') || take('E')) {
            if (!take('+')) take('-');
            if (!digits()) return fail("malformed number");
        }
        std::string copy(text_.substr(start, pos_ - start));
        double v = std::strtod(copy.c_str(), nullptr);
        if (!std::isfinite(v)) return fail("number out of range");
        *out = Json(v);
        return true;
    }

    bool hex4(uint32_t* out)
    {
        if (text_.size() - pos_ < 4) return fail("malformed escape");
        *out = 0;
        for (int i = 0; i < 4; i++, pos_++) {
            char c = text_[pos_];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                  : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return fail("malformed escape");
            *out = *out << 4 | static_cast<uint32_t>(d);
        }
        return true;
    }

    bool string(std::string* out)
    {
        pos_++;
        for (;;) {
            size_t run = pos_;
            while (pos_ < text_.size() && text_[pos_] != '"' && text_[pos_] != '\\' &&
                   static_cast<unsigned char>(text_[pos_]) >= 0x20)
                pos_++;
            std::string_view part = text_.substr(run, pos_ - run);
            if (!utf8Valid(part)) return fail("invalid UTF-8");
            out->append(part);
            if (pos_ >= text_.size()) return fail("unterminated string");
            char c = text_[pos_];
            if (c == '"') return pos_++, true;
            if (c != '\\') return fail("control character in a string");
            if (++pos_ >= text_.size()) return fail("unterminated string");
            switch (text_[pos_++]) {
            case '"': out->push_back('"'); break;
            case '\\': out->push_back('\\'); break;
            case '/': out->push_back('/'); break;
            case 'b': out->push_back('\b'); break;
            case 'f': out->push_back('\f'); break;
            case 'n': out->push_back('\n'); break;
            case 'r': out->push_back('\r'); break;
            case 't': out->push_back('\t'); break;
            case 'u': {
                uint32_t code, low;
                if (!hex4(&code)) return false;
                if (code >= 0xD800 && code < 0xDC00) {
                    if (!take('\\') || !take('u') || !hex4(&low) || low < 0xDC00 || low > 0xDFFF)
                        return fail("unpaired surrogate");
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                } else if (code >= 0xDC00 && code < 0xE000) {
                    return fail("unpaired surrogate");
                }
                detail::appendUtf8(out, code);
                break;
            }
            default: pos_--; return fail("unknown escape");
            }
        }
    }

    std::string_view text_;
    size_t pos_ = 0, errorAt_ = 0;
    const char* error_ = nullptr;
};

void dumpString(const std::string& text, std::string* out)
{
    out->push_back('"');
    for (size_t i = 0; i < text.size();) {
        size_t start = i;
        uint32_t c = detail::decodeUtf8(text, &i);
        switch (c) {
        case '"': out->append("\\\""); break;
        case '\\': out->append("\\\\"); break;
        case '\n': out->append("\\n"); break;
        case '\r': out->append("\\r"); break;
        case '\t': out->append("\\t"); break;
        default:
            if (c < 0x20 || c == 0x7F) out->append(format("\\u%04x", c));
            else if (c == 0xFFFD) out->append("\xEF\xBF\xBD");      // repairs malformed input
            else out->append(text, start, i - start);
        }
    }
    out->push_back('"');
}

void dumpValue(const Json& v, int indent, std::string* out)
{
    auto line = [&](int depth) {
        if (indent >= 0) out->push_back('\n'), out->append(static_cast<size_t>(depth) * 2, ' ');
    };
    int inner = indent < 0 ? -1 : indent + 1;
    switch (v.type()) {
    case Json::Null: out->append("null"); break;
    case Json::Bool: out->append(v.asBool() ? "true" : "false"); break;
    case Json::Number:
        out->append(std::isfinite(v.asNumber()) ? detail::numberText(v.asNumber()) : "null");
        break;
    case Json::String: dumpString(v.asString(), out); break;
    case Json::Array:
        out->push_back('[');
        for (size_t i = 0; i < v.items().size(); i++) {
            if (i) out->push_back(',');
            line(inner);
            dumpValue(v.items()[i], inner, out);
        }
        if (v.size()) line(indent);
        out->push_back(']');
        break;
    case Json::Object:
        out->push_back('{');
        for (size_t i = 0; i < v.members().size(); i++) {
            if (i) out->push_back(',');
            line(inner);
            dumpString(v.members()[i].first, out);
            out->append(indent < 0 ? ":" : ": ");
            dumpValue(v.members()[i].second, inner, out);
        }
        if (v.size()) line(indent);
        out->push_back('}');
        break;
    }
}

}  // namespace

Json Json::array(std::vector<Json> items)
{
    Json v;
    v.type_ = Array;
    v.items_ = std::move(items);
    return v;
}
Json Json::object(std::vector<Member> members)
{
    Json v;
    v.type_ = Object;
    v.members_ = std::move(members);
    return v;
}

bool Json::parse(std::string_view text, Json* out, std::string* error)
{
    Parser parser(text);
    Json value;
    if (!parser.document(&value)) {
        if (error) *error = parser.error();
        return false;
    }
    *out = std::move(value);
    return true;
}

std::string Json::dump(bool pretty) const
{
    std::string out;
    dumpValue(*this, pretty ? 0 : -1, &out);
    if (pretty) out.push_back('\n');
    return out;
}

bool Json::asBool(bool def) const { return type_ == Bool ? number_ != 0 : def; }
double Json::asNumber(double def) const { return type_ == Number ? number_ : def; }
int64_t Json::asInt(int64_t def) const
{
    // Outside this range the conversion would be undefined.
    if (type_ != Number || !(number_ >= -9223372036854775808.0 && number_ < 9223372036854775808.0))
        return def;
    return static_cast<int64_t>(number_);
}
const std::string& Json::asString() const { return type_ == String ? string_ : emptyString; }
std::string Json::asString(std::string_view def) const
{
    return type_ == String ? string_ : std::string(def);
}

const Json& Json::operator[](std::string_view key) const
{
    // The last one wins when a text repeats a name, as in other parsers.
    for (size_t i = members_.size(); i-- > 0;)
        if (members_[i].first == key) return members_[i].second;
    return nullJson;
}
bool Json::has(std::string_view key) const { return &(*this)[key] != &nullJson; }

void Json::set(std::string_view key, Json value)
{
    if (type_ != Object) *this = object();
    for (size_t i = members_.size(); i-- > 0;) {
        if (members_[i].first != key) continue;
        members_[i].second = std::move(value);
        return;
    }
    members_.emplace_back(std::string(key), std::move(value));
}
void Json::erase(std::string_view key)
{
    for (size_t i = members_.size(); i-- > 0;)
        if (members_[i].first == key) members_.erase(members_.begin() + static_cast<std::ptrdiff_t>(i));
}
void Json::push(Json value)
{
    if (type_ != Array) *this = array();
    items_.push_back(std::move(value));
}
std::vector<std::string> Json::strings() const
{
    std::vector<std::string> out;
    for (const Json& item : items_)
        if (item.isString()) out.push_back(item.string_);
    return out;
}

void Json::wipe()
{
    base::wipe(&string_);
    for (Json& item : items_) item.wipe();
    for (Member& member : members_) member.second.wipe();
    *this = Json();
}

}  // namespace base
