#include "url.h"

namespace web {

Url parseUrl(sv text) {
    Url u;
    std::string s;
    for (char c : trimSpace(text))
        if (c != '\t' && c != '\n' && c != '\r') s += c == '\\' ? '/' : c;
    size_t i = 0;
    // scheme
    size_t colon = 0;
    while (colon < s.size() && (isAlnum(s[colon]) || s[colon] == '+' || s[colon] == '-' || s[colon] == '.'))
        colon++;
    if (colon > 0 && colon < s.size() && s[colon] == ':' && isAlpha(s[0])) {
        u.scheme = lowerAscii(sv(s).substr(0, colon));
        i = colon + 1;
    }
    size_t hash = s.find('#', i);
    if (hash != std::string::npos) {
        u.hasFragment = true;
        u.fragment = s.substr(hash + 1);
        s.erase(hash);
    }
    // Opaque paths (data:, mailto:, javascript:, about:) keep everything.
    bool special = u.scheme == "http" || u.scheme == "https" || u.scheme == "file" || u.scheme == "ftp" ||
                   u.scheme.empty();
    if (!special && s.compare(i, 2, "//") != 0) {
        u.path = s.substr(i);
        u.valid = true;
        return u;
    }
    size_t question = s.find('?', i);
    if (question != std::string::npos) {
        u.hasQuery = true;
        u.query = s.substr(question + 1);
        s.erase(question);
    }
    if (s.compare(i, 2, "//") == 0) {
        u.hasAuthority = true;
        i += 2;
        if (!u.scheme.empty() && u.scheme != "file")
            while (i < s.size() && s[i] == '/') i++;        // "http:///host" as browsers do
        size_t end = s.find('/', i);
        if (end == std::string::npos) end = s.size();
        std::string authority = s.substr(i, end - i);
        size_t at = authority.rfind('@');
        if (at != std::string::npos) {
            u.userinfo = authority.substr(0, at);
            authority.erase(0, at + 1);
        }
        size_t portColon = authority.rfind(':');
        if (portColon != std::string::npos && authority.find(']', portColon) == std::string::npos) {
            u.port = authority.substr(portColon + 1);
            authority.erase(portColon);
            for (char c : u.port)
                if (!isDigit(c)) return u;      // invalid
        }
        u.host = lowerAscii(authority);
        i = end;
    }
    u.path = s.substr(i);
    u.valid = true;
    return u;
}

static std::string removeDotSegments(const std::string& path) {
    std::vector<std::string> out;
    size_t i = 0;
    bool trailingSlash = false;
    while (i <= path.size()) {
        size_t slash = path.find('/', i);
        if (slash == std::string::npos) slash = path.size();
        std::string seg = path.substr(i, slash - i);
        trailingSlash = false;
        if (seg == ".." || equalsIgnoreCase(seg, "%2e%2e") || equalsIgnoreCase(seg, ".%2e") ||
            equalsIgnoreCase(seg, "%2e.")) {
            if (!out.empty()) out.pop_back();
            trailingSlash = true;
        } else if (seg == "." || equalsIgnoreCase(seg, "%2e")) {
            trailingSlash = true;
        } else if (i > 0 || !seg.empty()) {
            out.push_back(seg);
        }
        i = slash + 1;
    }
    std::string result;
    for (const std::string& seg : out) result += "/" + seg;
    if (trailingSlash || result.empty()) result += "/";
    return result;
}

static std::string escapeSpaces(const std::string& s) {
    std::string out;
    for (char c : s) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u == '"' || u == '<' || u == '>' || u == '`' || u == 0x7F) {
            static const char kHex[] = "0123456789ABCDEF";
            out += '%';
            out += kHex[u >> 4];
            out += kHex[u & 15];
        } else {
            out += c;
        }
    }
    return out;
}

std::string Url::str(bool withFragment) const {
    std::string out;
    if (!scheme.empty()) out += scheme + ":";
    if (hasAuthority) {
        out += "//";
        if (!userinfo.empty()) out += userinfo + "@";
        out += host;
        if (!port.empty()) out += ":" + port;
    }
    out += escapeSpaces(path);
    if (hasQuery) out += "?" + escapeSpaces(query);
    if (hasFragment && withFragment) out += "#" + fragment;
    return out;
}

std::string resolveUrl(sv baseText, sv reference) {
    Url r = parseUrl(reference);
    if (!r.valid) return "";
    bool specialScheme = r.scheme == "http" || r.scheme == "https" || r.scheme == "file" || r.scheme == "ftp";
    if (!r.scheme.empty()) {
        Url b = parseUrl(baseText);
        // "http:foo" is relative to a base of the same scheme.
        if (!(specialScheme && !r.hasAuthority && b.scheme == r.scheme && b.hasAuthority)) {
            if (specialScheme) {
                if (!r.hasAuthority && r.scheme != "file") return "";
                r.path = removeDotSegments(r.path.empty() ? "/" : r.path);
                if ((r.scheme == "http" && r.port == "80") || (r.scheme == "https" && r.port == "443")) r.port.clear();
            }
            return r.str();
        }
        r.scheme.clear();
    }
    Url b = parseUrl(baseText);
    if (!b.valid || b.scheme.empty()) return "";
    bool baseSpecial = b.scheme == "http" || b.scheme == "https" || b.scheme == "file" || b.scheme == "ftp";
    if (!baseSpecial && !b.hasAuthority) {
        // Only a fragment can be resolved against an opaque base.
        if (r.path.empty() && !r.hasQuery && !r.hasAuthority && r.hasFragment) {
            b.hasFragment = true;
            b.fragment = r.fragment;
            return b.str();
        }
        return "";
    }
    Url t;
    t.valid = true;
    t.scheme = b.scheme;
    t.hasFragment = r.hasFragment;
    t.fragment = r.fragment;
    if (r.hasAuthority) {
        t.hasAuthority = true;
        t.userinfo = r.userinfo;
        t.host = r.host;
        t.port = r.port;
        t.path = removeDotSegments(r.path.empty() ? "/" : r.path);
        t.hasQuery = r.hasQuery;
        t.query = r.query;
    } else {
        t.hasAuthority = b.hasAuthority;
        t.userinfo = b.userinfo;
        t.host = b.host;
        t.port = b.port;
        if (r.path.empty()) {
            t.path = b.path.empty() ? "/" : b.path;
            t.hasQuery = r.hasQuery ? true : b.hasQuery;
            t.query = r.hasQuery ? r.query : b.query;
        } else {
            if (r.path[0] == '/') {
                t.path = removeDotSegments(r.path);
            } else {
                std::string merged = b.path;
                size_t slash = merged.rfind('/');
                merged = slash == std::string::npos ? "/" : merged.substr(0, slash + 1);
                t.path = removeDotSegments(merged + r.path);
            }
            t.hasQuery = r.hasQuery;
            t.query = r.query;
        }
    }
    if ((t.scheme == "http" && t.port == "80") || (t.scheme == "https" && t.port == "443")) t.port.clear();
    return t.str();
}

std::string urlWithoutFragment(sv url) {
    size_t hash = url.find('#');
    return std::string(hash == sv::npos ? url : url.substr(0, hash));
}

std::string urlFragment(sv url) {
    size_t hash = url.find('#');
    return hash == sv::npos ? std::string() : percentDecode(url.substr(hash + 1));
}

std::string percentDecode(sv text) {
    std::string out;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '%' && i + 2 < text.size() && isHex(text[i + 1]) && isHex(text[i + 2])) {
            out += char(hexValue(text[i + 1]) * 16 + hexValue(text[i + 2]));
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

std::string formUrlEncode(sv bytes) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (char c : bytes) {
        unsigned char u = static_cast<unsigned char>(c);
        if (isAlnum(c) || c == '*' || c == '-' || c == '.' || c == '_') out += c;
        else if (c == ' ') out += '+';
        else {
            out += '%';
            out += kHex[u >> 4];
            out += kHex[u & 15];
        }
    }
    return out;
}

std::string base64Decode(sv text, bool* ok) {
    std::string out;
    uint32_t acc = 0;
    int bits = 0;
    bool valid = true;
    for (char c : text) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (isDigit(c)) v = c - '0' + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else if (c == '=' || isSpace(c)) continue;
        else { valid = false; continue; }
        acc = acc << 6 | uint32_t(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += char((acc >> bits) & 0xFF);
        }
    }
    if (ok) *ok = valid;
    return out;
}

bool decodeDataUrl(sv url, std::string* contentType, std::string* data) {
    if (!startsWithIgnoreCase(url, "data:")) return false;
    size_t comma = url.find(',');
    if (comma == sv::npos) return false;
    sv meta = url.substr(5, comma - 5);
    sv body = url.substr(comma + 1);
    size_t hash = body.find('#');
    if (hash != sv::npos) body = body.substr(0, hash);
    bool base64 = false;
    if (meta.size() >= 7 && equalsIgnoreCase(trimSpace(meta.substr(meta.size() - 7)), ";base64")) {
        base64 = true;
        meta = meta.substr(0, meta.size() - 7);
    }
    *contentType = meta.empty() ? "text/plain;charset=US-ASCII" : std::string(trimSpace(meta));
    std::string decoded = percentDecode(body);
    if (base64) {
        bool ok;
        *data = base64Decode(decoded, &ok);
        return ok;
    }
    *data = decoded;
    return true;
}

}  // namespace web
