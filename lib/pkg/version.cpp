// Versions and version ranges.
#include <pkg/pkg.h>

#include <algorithm>

namespace pkg {
namespace {

bool number(std::string_view text, uint32_t* out)
{
    if (text.empty() || text.size() > 9 || (text.size() > 1 && text[0] == '0')) return false;
    uint32_t v = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + static_cast<uint32_t>(c - '0');
    }
    *out = v;
    return true;
}
bool digits(std::string_view text)
{
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}
bool identifiers(std::string_view text, bool numbers, std::vector<std::string>* out)
{
    for (size_t at = 0; at <= text.size();) {
        size_t dot = std::min(text.find('.', at), text.size());
        std::string_view part = text.substr(at, dot - at);
        at = dot + 1;
        if (part.empty() || part.size() > 40) return false;
        for (char c : part)
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-'))
                return false;
        uint32_t ignored;
        if (numbers && digits(part) && !number(part, &ignored)) return false;
        if (out) out->push_back(std::string(part));
    }
    return true;
}

// Reads "1", "1.2", "1.x", "1.2.3-rc.1+build"; *parts = numbers that were given.
bool parsePartial(std::string_view text, Version* v, int* parts)
{
    *v = Version();
    *parts = 0;
    if (size_t plus = text.find('+'); plus != std::string_view::npos) {
        if (!identifiers(text.substr(plus + 1), false, nullptr)) return false;
        text = text.substr(0, plus);
    }
    size_t dash = text.find('-');
    std::string_view core = text.substr(0, dash);
    uint32_t* fields[3] = {&v->major, &v->minor, &v->patch};
    bool open = false;                          // an "x" was seen
    int count = 0;
    for (size_t at = 0; at <= core.size(); count++) {
        size_t dot = std::min(core.find('.', at), core.size());
        std::string_view part = core.substr(at, dot - at);
        at = dot + 1;
        if (count == 3) return false;
        if (part == "x" || part == "X" || part == "*") open = true;
        else if (open || !number(part, fields[count])) return false;
        else (*parts)++;
    }
    if (dash == std::string_view::npos) return true;
    return *parts == 3 && identifiers(text.substr(dash + 1), true, &v->prerelease);
}

}  // namespace

bool Version::parse(std::string_view text, Version* out)
{
    int parts;
    if (text.empty() || text.size() > 100 || text.find_first_of("xX*") < text.find_first_of("-+"))
        return false;
    return parsePartial(text, out, &parts) && parts > 0;
}

std::string Version::str() const
{
    std::string s = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
    for (size_t i = 0; i < prerelease.size(); i++) s += (i ? "." : "-") + prerelease[i];
    return s;
}

int compare(const Version& a, const Version& b)
{
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    if (a.prerelease.empty() || b.prerelease.empty())
        return static_cast<int>(a.prerelease.empty()) - static_cast<int>(b.prerelease.empty());
    for (size_t i = 0; i < a.prerelease.size() && i < b.prerelease.size(); i++) {
        const std::string &x = a.prerelease[i], &y = b.prerelease[i];
        if (x == y) continue;
        bool dx = digits(x), dy = digits(y);
        if (dx != dy) return dx ? -1 : 1;       // numbers before words
        if (dx && x.size() != y.size()) return x.size() < y.size() ? -1 : 1;
        return x < y ? -1 : 1;
    }
    return a.prerelease.size() == b.prerelease.size() ? 0
         : a.prerelease.size() < b.prerelease.size() ? -1 : 1;
}

bool Range::parse(std::string_view text, Range* out)
{
    *out = Range();
    if (text.size() > 200) return false;
    out->text_ = std::string(text);
    for (size_t at = 0; at <= text.size();) {
        size_t bar = std::min(text.find("||", at), text.size());
        std::string_view part = text.substr(at, bar - at);
        at = bar + 2;
        std::vector<Comparator> all;
        bool any = false;
        for (size_t i = 0; i < part.size();) {
            if (part[i] == ' ') { i++; continue; }
            any = true;
            std::string_view op;
            for (std::string_view known : {">=", "<=", ">", "<", "=", "^", "~"})
                if (part.substr(i, known.size()) == known) { op = known; break; }
            i += op.size();
            while (i < part.size() && part[i] == ' ') i++;
            size_t end = std::min(part.find(' ', i), part.size());
            Version v;
            int parts;
            if (end == i || !parsePartial(part.substr(i, end - i), &v, &parts)) return false;
            i = end;
            // The first version behind everything that shares `keep` numbers.
            auto next = [&](int keep) {
                Version n;
                n.major = v.major + (keep == 1);
                n.minor = keep == 1 ? 0 : v.minor + (keep == 2);
                n.patch = keep == 3 ? v.patch + 1 : 0;
                return n;
            };
            if (!parts) {                       // "*", and ">=*"
                if (op == "<" || op == ">") return false;
                continue;
            }
            if (op == ">=") all.push_back({GreaterEqual, v});
            else if (op == "<") all.push_back({Less, v});
            else if (op == ">") {
                if (parts == 3) all.push_back({Greater, v});
                else all.push_back({GreaterEqual, next(parts)});
            } else if (op == "<=") {
                if (parts == 3) all.push_back({LessEqual, v});
                else all.push_back({Less, next(parts)});
            } else if (op == "^") {
                int keep = v.major || parts == 1 ? 1 : v.minor || parts == 2 ? 2 : 3;
                all.push_back({GreaterEqual, v});
                all.push_back({Less, next(keep)});
            } else if (op == "~") {
                all.push_back({GreaterEqual, v});
                all.push_back({Less, next(parts == 1 ? 1 : 2)});
            } else if (parts == 3) {
                all.push_back({Equal, v});
            } else {
                all.push_back({GreaterEqual, v});
                all.push_back({Less, next(parts)});
            }
        }
        if (!any) return false;
        out->any_.push_back(std::move(all));
    }
    return true;
}

bool Range::matches(const Version& v) const
{
    if (any_.empty()) return v.prerelease.empty();
    for (const auto& all : any_) {
        bool ok = true, named = v.prerelease.empty();
        for (const Comparator& c : all) {
            int order = compare(v, c.version);
            ok = ok && (c.op == Less ? order < 0 : c.op == LessEqual ? order <= 0
                      : c.op == Greater ? order > 0 : c.op == GreaterEqual ? order >= 0 : order == 0);
            named = named || (!c.version.prerelease.empty() && c.version.major == v.major &&
                              c.version.minor == v.minor && c.version.patch == v.patch);
        }
        if (ok && named) return true;
    }
    return false;
}

}  // namespace pkg
