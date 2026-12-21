// A small JSON value with a strict parser (depth and size limited).
#pragma once

#include <initializer_list>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace base {

class Json {
public:
    enum Type { Null, Bool, Number, String, Array, Object };
    using Member = std::pair<std::string, Json>;

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool v) : type_(Bool), number_(v) {}
    Json(int v) : type_(Number), number_(v) {}
    Json(int64_t v) : type_(Number), number_(static_cast<double>(v)) {}
    Json(double v) : type_(Number), number_(v) {}
    // size_t, uint32_t, long, ...: whole numbers are exact up to 2^53.
    template <class T, std::enable_if_t<std::is_integral_v<T>, int> = 0>
    Json(T v) : type_(Number), number_(static_cast<double>(v)) {}
    Json(const char* v) : type_(String), string_(v) {}
    Json(std::string v) : type_(String), string_(std::move(v)) {}
    static Json array(std::vector<Json> items = {});
    static Json object(std::vector<Member> members = {});

    // Returns false and describes the problem (with line number) in *error.
    // Limits: 100 nested levels, 64 MB.  Strings must be valid UTF-8.
    static bool parse(std::string_view text, Json* out, std::string* error = nullptr);
    std::string dump(bool pretty = false) const;

    Type type() const { return type_; }
    bool isNull() const { return type_ == Null; }
    bool isObject() const { return type_ == Object; }
    bool isArray() const { return type_ == Array; }
    bool isString() const { return type_ == String; }

    // Lenient getters: the default when the type differs.
    bool asBool(bool def = false) const;
    double asNumber(double def = 0) const;
    int64_t asInt(int64_t def = 0) const;
    const std::string& asString() const;                        // "" default
    std::string asString(std::string_view def) const;

    // Objects keep insertion order.  Missing members read as null; of repeated
    // names in a parsed text the last one counts.
    const Json& operator[](std::string_view key) const;
    const Json& operator[](const char* key) const { return (*this)[std::string_view(key)]; }
    bool has(std::string_view key) const;
    void set(std::string_view key, Json value);
    void erase(std::string_view key);
    const std::vector<Member>& members() const { return members_; }

    const std::vector<Json>& items() const { return items_; }
    std::vector<Json>& items() { return items_; }
    size_t size() const { return type_ == Object ? members_.size() : items_.size(); }
    void push(Json value);
    std::vector<std::string> strings() const;                   // of an array
    void wipe();        // overwrites every text in it (passwords), then becomes null

private:
    Type type_ = Null;
    double number_ = 0;
    std::string string_;
    std::vector<Json> items_;
    std::vector<Member> members_;
};

}  // namespace base
