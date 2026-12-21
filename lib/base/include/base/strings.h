// Text helpers.  Strings are UTF-8 everywhere.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace base {

std::string format(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::vector<std::string> split(std::string_view text, char separator, bool keepEmpty = true);
std::string join(const std::vector<std::string>& parts, std::string_view separator);
std::string trim(std::string_view text);
bool startsWith(std::string_view text, std::string_view prefix);
bool endsWith(std::string_view text, std::string_view suffix);
bool contains(std::string_view text, std::string_view part);
std::string replaceAll(std::string text, std::string_view from, std::string_view to);
// Lower case for Latin and Cyrillic; used for searching and sorting.
std::string lower(std::string_view text);
bool matches(std::string_view text, std::string_view query);    // case-insensitive find
// "file9" before "file10", case-insensitive, stable for equal names.
int naturalCompare(std::string_view a, std::string_view b);
size_t utf8Length(std::string_view text);
bool utf8Valid(std::string_view text);
bool parseInt(std::string_view text, int64_t* out);
bool parseDouble(std::string_view text, double* out);

std::string humanSize(uint64_t bytes);          // "1.4 MB", units of 1024, translated
std::string percentEncode(std::string_view text, std::string_view keep = "/");
std::string percentDecode(std::string_view text);
std::string hex(const void* data, size_t size);
void wipe(std::string* text);                   // overwrites secrets, then clears

}  // namespace base
