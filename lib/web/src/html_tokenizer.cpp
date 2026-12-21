// The tokenizer works on a growing buffer and scans whole tokens; when a
// token is incomplete it rewinds and asks for more input.  This is equivalent
// to the standard's character state machine for complete input.
#include "html.h"

namespace web {

uint32_t fixNumericReference(uint32_t v);

const std::string* HtmlToken::attr(sv name) const {
    for (const HtmlAttr& a : attrs)
        if (a.name == name) return &a.value;
    return nullptr;
}

void HtmlTokenizer::append(sv text) {
    buf_.reserve(buf_.size() + text.size());
    for (char c : text) {
        if (pendingCr_) {
            pendingCr_ = false;
            if (c == '\n') continue;        // CR LF was already written as LF
        }
        if (c == '\r') {
            buf_ += '\n';
            pendingCr_ = true;
        } else if (c != '\0') {             // NUL is dropped (a parse error anyway)
            buf_ += c;
        }
    }
}

size_t HtmlTokenizer::charRef(size_t i, size_t end, bool inAttribute, std::string& out) const {
    size_t j = i + 1;
    if (j >= end) return 0;
    if (buf_[j] == '#') {
        j++;
        bool hex = j < end && (buf_[j] == 'x' || buf_[j] == 'X');
        if (hex) j++;
        size_t digits = j;
        uint32_t v = 0;
        for (; j < end && (hex ? isHex(buf_[j]) : isDigit(buf_[j])); j++)
            if (v < 0x110000) v = v * (hex ? 16 : 10) + uint32_t(hexValue(buf_[j]));
        if (j == digits) return 0;
        if (j < end && buf_[j] == ';') j++;
        appendUtf8(out, fixNumericReference(v));
        return j - i;
    }
    size_t start = j;
    while (j < end && isAlnum(buf_[j]) && j - start < 40) j++;
    if (j == start) return 0;
    sv name(buf_.data() + start, j - start);
    uint32_t cps[2];
    bool legacy;
    if (j < end && buf_[j] == ';') {
        if (int n = lookupEntity(name, cps, &legacy)) {
            for (int k = 0; k < n; k++) appendUtf8(out, cps[k]);
            return j + 1 - i;
        }
    }
    // Names that are also valid without the semicolon: longest prefix wins.
    for (size_t len = name.size() < 6 ? name.size() : 6; len >= 2; len--) {
        int n = lookupEntity(name.substr(0, len), cps, &legacy);
        if (!n || !legacy) continue;
        if (inAttribute) {
            char following = start + len < end ? buf_[start + len] : 0;
            if (following == '=' || isAlnum(following)) return 0;
        }
        for (int k = 0; k < n; k++) appendUtf8(out, cps[k]);
        return 1 + len;
    }
    return 0;
}

void HtmlTokenizer::appendDecoded(std::string& out, size_t from, size_t to, bool inAttr) const {
    while (from < to) {
        size_t amp = buf_.find('&', from);
        if (amp == std::string::npos || amp >= to) amp = to;
        out.append(buf_, from, amp - from);
        if (amp >= to) break;
        size_t used = charRef(amp, to, inAttr, out);
        if (!used) {
            out += '&';
            used = 1;
        }
        from = amp + used;
    }
}

bool HtmlTokenizer::next(HtmlToken& t) {
    t.type = HtmlToken::Eof;
    t.tag = T_NONE;
    t.selfClosing = t.forceQuirks = t.hasPublic = t.hasSystem = false;
    t.data.clear();
    t.publicId.clear();
    t.systemId.clear();
    t.attrs.clear();
    if (!eof_ && buf_.size() < retryAt_) return false;
    if (pos_ > 65536 && pos_ > buf_.size() / 2) {
        buf_.erase(0, pos_);
        pos_ = 0;
    }
    auto needMore = [&] {
        // Large pending tokens are rescanned only after the buffer has grown
        // by half of their size, which keeps the total work linear.
        retryAt_ = buf_.size() + (buf_.size() - pos_) / 2 + 1;
        return false;
    };
    for (;;) {
        retryAt_ = 0;
        if (state_ != Data) {
            if (pos_ >= buf_.size()) return eof_ ? true : false;
            if (lexRawText(t)) return true;
            return eof_ ? true : needMore();
        }
        size_t end = buf_.size();
        if (pos_ >= end) return eof_;
        size_t textStart = pos_;
        if (buf_[pos_] == '<') {
            Result r = lexMarkup(t);
            if (r == Ok) return true;
            if (r == More) return needMore();
            if (r == Skip) continue;
            textStart = pos_ + 1;           // a '<' that starts no markup is text
        }
        size_t stop = buf_.find('<', textStart);
        if (stop == std::string::npos) stop = end;
        if (!eof_ && stop == end) {
            // Do not cut a character reference in two.
            size_t amp = buf_.rfind('&', end - 1);
            if (amp != std::string::npos && amp >= pos_ && end - amp < 40 &&
                buf_.find(';', amp) == std::string::npos)
                stop = amp;
            if (stop == pos_) return needMore();
        }
        t.type = HtmlToken::Character;
        appendDecoded(t.data, pos_, stop, false);
        pos_ = stop;
        return true;
    }
}

HtmlTokenizer::Result HtmlTokenizer::lexMarkup(HtmlToken& t) {
    size_t avail = buf_.size() - pos_;
    if (avail < 2) return eof_ ? NotATag : More;
    char c = buf_[pos_ + 1];
    if (isAlpha(c)) return lexTag(t, pos_ + 1, false);
    if (c == '/') {
        if (avail < 3) return eof_ ? NotATag : More;
        char d = buf_[pos_ + 2];
        if (isAlpha(d)) return lexTag(t, pos_ + 2, true);
        if (d == '>') {
            pos_ += 3;
            return Skip;
        }
        return lexBogusComment(t, pos_ + 2);
    }
    if (c == '?') return lexBogusComment(t, pos_ + 1);
    if (c != '!') return NotATag;
    sv rest(buf_.data() + pos_, avail);
    if (rest.substr(0, 4) == "<!--") return lexComment(t);
    if (startsWithIgnoreCase(rest, "<!doctype")) return lexDoctype(t);
    if (rest.substr(0, 9) == "<![CDATA[" && cdata_) {
        size_t close = buf_.find("]]>", pos_ + 9);
        if (close == std::string::npos && !eof_) return More;
        size_t stop = close == std::string::npos ? buf_.size() : close;
        t.type = HtmlToken::Character;
        t.data.assign(buf_, pos_ + 9, stop - pos_ - 9);
        pos_ = close == std::string::npos ? stop : close + 3;
        return t.data.empty() ? Skip : Ok;
    }
    if (!eof_ && avail < 9) {
        std::string have = lowerAscii(rest);
        if (sv("<!--").substr(0, avail) == have || sv("<!doctype").substr(0, avail) == have ||
            (cdata_ && sv("<![CDATA[").substr(0, avail) == rest))
            return More;
    }
    return lexBogusComment(t, pos_ + 2);
}

HtmlTokenizer::Result HtmlTokenizer::lexTag(HtmlToken& t, size_t start, bool endTag) {
    size_t i = start, n = buf_.size();
    // End of input inside a tag: the tag is dropped.
    auto incomplete = [&] {
        if (!eof_) return More;
        pos_ = n;
        return Skip;
    };
    auto delimiter = [&](char c) { return isSpace(c) || c == '/' || c == '>'; };
    while (i < n && !delimiter(buf_[i])) i++;
    if (i >= n) return incomplete();
    t.data = lowerAscii(sv(buf_).substr(start, i - start));
    t.attrs.clear();
    t.selfClosing = false;
    std::string name, value;
    for (;;) {
        while (i < n && isSpace(buf_[i])) i++;
        if (i >= n) return incomplete();
        char c = buf_[i];
        if (c == '>') {
            i++;
            break;
        }
        if (c == '/') {
            if (i + 1 >= n) return incomplete();
            if (buf_[i + 1] == '>') {
                t.selfClosing = true;
                i += 2;
                break;
            }
            i++;
            continue;
        }
        size_t nameStart = i;
        if (c == '=') i++;                  // a leading '=' belongs to the name
        while (i < n && !delimiter(buf_[i]) && buf_[i] != '=') i++;
        if (i >= n) return incomplete();
        name = lowerAscii(sv(buf_).substr(nameStart, i - nameStart));
        while (i < n && isSpace(buf_[i])) i++;
        if (i >= n) return incomplete();
        value.clear();
        if (buf_[i] == '=') {
            i++;
            while (i < n && isSpace(buf_[i])) i++;
            if (i >= n) return incomplete();
            char q = buf_[i];
            if (q == '"' || q == '\'') {
                size_t close = buf_.find(q, i + 1);
                if (close == std::string::npos) return incomplete();
                appendDecoded(value, i + 1, close, true);
                i = close + 1;
            } else if (q != '>') {
                size_t valueStart = i;
                while (i < n && !isSpace(buf_[i]) && buf_[i] != '>') i++;
                if (i >= n) return incomplete();
                appendDecoded(value, valueStart, i, true);
            }
        }
        bool duplicate = false;
        for (const HtmlAttr& a : t.attrs) duplicate = duplicate || a.name == name;
        if (!duplicate && !endTag && t.attrs.size() < kMaxAttributes)
            t.attrs.push_back({name, value});
    }
    t.type = endTag ? HtmlToken::EndTag : HtmlToken::StartTag;
    t.tag = tagFromName(t.data);
    pos_ = i;
    return Ok;
}

HtmlTokenizer::Result HtmlTokenizer::lexComment(HtmlToken& t) {
    size_t i = pos_ + 4, n = buf_.size();
    if (!eof_ && n - i < 2) return More;
    t.type = HtmlToken::Comment;
    if (i < n && buf_[i] == '>') {          // <!-->
        pos_ = i + 1;
        return Ok;
    }
    if (i + 1 < n && buf_[i] == '-' && buf_[i + 1] == '>') {    // <!--->
        pos_ = i + 2;
        return Ok;
    }
    for (size_t j = i;;) {
        size_t d = buf_.find("--", j);
        if (d == std::string::npos) break;
        if (d + 2 >= n) break;
        if (buf_[d + 2] == '>') {
            t.data.assign(buf_, i, d - i);
            pos_ = d + 3;
            return Ok;
        }
        if (buf_[d + 2] == '!') {
            if (d + 3 >= n) break;
            if (buf_[d + 3] == '>') {
                t.data.assign(buf_, i, d - i);
                pos_ = d + 4;
                return Ok;
            }
        }
        j = d + 1;
    }
    if (!eof_) return More;
    t.data.assign(buf_, i, n - i);
    for (int k = 0; k < 2 && !t.data.empty() && t.data.back() == '-'; k++) t.data.pop_back();
    pos_ = n;
    return Ok;
}

HtmlTokenizer::Result HtmlTokenizer::lexBogusComment(HtmlToken& t, size_t from) {
    size_t close = buf_.find('>', from);
    if (close == std::string::npos && !eof_) return More;
    size_t stop = close == std::string::npos ? buf_.size() : close;
    t.type = HtmlToken::Comment;
    t.data.assign(buf_, from, stop - from);
    pos_ = close == std::string::npos ? stop : close + 1;
    return Ok;
}

HtmlTokenizer::Result HtmlTokenizer::lexDoctype(HtmlToken& t) {
    size_t close = buf_.find('>', pos_ + 9);
    if (close == std::string::npos && !eof_) return More;
    size_t stop = close == std::string::npos ? buf_.size() : close;
    sv s = sv(buf_).substr(pos_ + 9, stop - pos_ - 9);
    t.type = HtmlToken::Doctype;
    t.forceQuirks = close == std::string::npos;
    size_t i = 0;
    auto skipSpace = [&] { while (i < s.size() && isSpace(s[i])) i++; };
    auto quoted = [&](std::string& out) {
        char q = s[i++];
        size_t e = s.find(q, i);
        if (e == std::string::npos) {
            t.forceQuirks = true;
            e = s.size();
        }
        out = std::string(s.substr(i, e - i));
        i = e < s.size() ? e + 1 : e;
    };
    skipSpace();
    size_t nameStart = i;
    while (i < s.size() && !isSpace(s[i])) i++;
    t.data = lowerAscii(s.substr(nameStart, i - nameStart));
    if (t.data.empty()) t.forceQuirks = true;
    skipSpace();
    if (startsWithIgnoreCase(s.substr(i), "public")) {
        i += 6;
        skipSpace();
        if (i < s.size() && (s[i] == '"' || s[i] == '\'')) {
            t.hasPublic = true;
            quoted(t.publicId);
            skipSpace();
            if (i < s.size() && (s[i] == '"' || s[i] == '\'')) {
                t.hasSystem = true;
                quoted(t.systemId);
            } else if (i < s.size()) {
                t.forceQuirks = true;
            }
        } else {
            t.forceQuirks = true;
        }
    } else if (startsWithIgnoreCase(s.substr(i), "system")) {
        i += 6;
        skipSpace();
        if (i < s.size() && (s[i] == '"' || s[i] == '\'')) {
            t.hasSystem = true;
            quoted(t.systemId);
        } else {
            t.forceQuirks = true;
        }
    } else if (i < s.size()) {
        t.forceQuirks = true;
    }
    pos_ = close == std::string::npos ? stop : close + 1;
    return Ok;
}

// Finds the end tag that closes the current raw text element, honouring the
// "<!-- <script> -->" escapes of script data.
size_t HtmlTokenizer::findEndTag(size_t from) const {
    size_t n = buf_.size();
    bool script = state_ == ScriptData;
    int escape = 0;                         // 1 escaped, 2 double escaped
    auto tagAt = [&](size_t i, sv name) {
        if (i + name.size() >= n) return false;
        if (!equalsIgnoreCase(sv(buf_).substr(i, name.size()), name)) return false;
        char d = buf_[i + name.size()];
        return isSpace(d) || d == '/' || d == '>';
    };
    for (size_t i = from; i < n;) {
        size_t lt = script && escape ? buf_.find_first_of("<-", i) : buf_.find('<', i);
        if (lt == std::string::npos) break;
        i = lt;
        if (buf_[i] == '-') {
            if (buf_.compare(i, 3, "-->") == 0) {
                escape = 0;
                i += 3;
            } else {
                i++;
            }
            continue;
        }
        if (script && escape == 0 && buf_.compare(i, 4, "<!--") == 0) {
            escape = 1;
            i += 2;                         // the dashes may already end it: <!-->
            continue;
        }
        if (script && escape == 1 && tagAt(i + 1, "script")) {
            escape = 2;
            i += 7;
            continue;
        }
        if (i + 1 < n && buf_[i + 1] == '/' && tagAt(i + 2, endTag_)) {
            if (escape != 2) return i;
            escape = 1;
            i += 2 + endTag_.size();
            continue;
        }
        i++;
    }
    return std::string::npos;
}

bool HtmlTokenizer::lexRawText(HtmlToken& t) {
    size_t n = buf_.size();
    if (state_ == Plaintext) {
        t.type = HtmlToken::Character;
        t.data.assign(buf_, pos_, n - pos_);
        pos_ = n;
        return true;
    }
    size_t e = findEndTag(pos_);
    if (e == std::string::npos) {
        if (!eof_) return false;
        e = n;
    }
    if (e > pos_) {
        t.type = HtmlToken::Character;
        if (state_ == Rcdata) appendDecoded(t.data, pos_, e, false);
        else t.data.assign(buf_, pos_, e - pos_);
        pos_ = e;
        return true;
    }
    Result r = lexTag(t, pos_ + 2, true);
    if (r == More) return false;
    state_ = Data;
    if (r == Skip) t.type = HtmlToken::Eof;
    return true;
}

}  // namespace web
