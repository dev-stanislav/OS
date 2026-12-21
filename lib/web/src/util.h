// Small text helpers shared by the whole engine.  Text is UTF-8 everywhere.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace web {

using sv = std::string_view;

inline bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
inline bool isDigit(char c) { return c >= '0' && c <= '9'; }
inline bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool isAlnum(char c) { return isAlpha(c) || isDigit(c); }
inline bool isHex(char c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
inline char lowerChar(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
inline int hexValue(char c) { return isDigit(c) ? c - '0' : (lowerChar(c) - 'a' + 10); }

std::string lowerAscii(sv text);
bool equalsIgnoreCase(sv a, sv b);              // ASCII only
bool startsWithIgnoreCase(sv text, sv prefix);
sv trimSpace(sv text);
// Collapses runs of ASCII white space to one space and trims.
std::string collapseSpace(sv text);
std::vector<sv> splitSpace(sv text);

void appendUtf8(std::string& out, uint32_t cp);
// Decodes one character; invalid input gives U+FFFD and consumes one byte.
uint32_t decodeUtf8(const char* p, const char* end, int* length);
inline int utf8Length(unsigned char lead) {
    return lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
}
inline bool isUtf8Continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }
uint32_t lowerCodepoint(uint32_t cp);           // Latin, Greek, Cyrillic
uint32_t upperCodepoint(uint32_t cp);
std::string lowerText(sv text);
std::string upperText(sv text);
// A CSS/HTML number at the start of `text`; returns the number of bytes used.
size_t parseNumber(sv text, double* out);
bool parseInteger(sv text, int* out);           // HTML "rules for parsing integers"
std::string formatNumber(double value);         // shortest readable form, for serialising

// Deterministic 32-bit hash (FNV-1a).
inline uint32_t hashBytes(const char* p, size_t n, uint32_t h = 2166136261u) {
    for (size_t i = 0; i < n; i++) h = (h ^ static_cast<unsigned char>(p[i])) * 16777619u;
    return h;
}

}  // namespace web
