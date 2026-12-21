// UTF-8 text helpers for editing: characters as the user sees them, words and
// caseless comparison.  Offsets are bytes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace mk::utf {

// Decodes the character at *pos and moves past it.  An invalid byte yields
// 0xDC00 + byte (never produced by valid text) and moves by one.
char32_t decode(std::string_view s, size_t* pos);
void append(std::string& out, char32_t cp);
size_t charStart(std::string_view s, size_t pos);       // moves back to a boundary
int length(std::string_view s);                         // in characters

// Neighbouring caret positions: a base character with its accents, an emoji
// sequence, a flag or CR LF count as one.
size_t nextGrapheme(std::string_view s, size_t pos);
size_t prevGrapheme(std::string_view s, size_t pos);
size_t graphemeStart(std::string_view s, size_t pos);   // snaps into a boundary

bool isSpace(char32_t c);
bool isWord(char32_t c);                                // letters, digits, underscore
size_t nextWord(std::string_view s, size_t pos);        // end of this or the next word
size_t prevWord(std::string_view s, size_t pos);        // start of this or the previous
void wordAt(std::string_view s, size_t pos, size_t* start, size_t* end);  // double click

char32_t fold(char32_t c);                              // simple lower case
std::string folded(std::string_view s);

// Typed or pasted text without control characters.  Line breaks are kept,
// turned into spaces or removed.
enum class Breaks { Keep, Space };
std::string clean(std::string_view s, Breaks breaks);

}  // namespace mk::utf
