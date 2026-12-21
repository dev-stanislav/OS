// Translations, plural forms, dates.
#include <base/files.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <base/system.h>

#include <pthread.h>
#include <time.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <unordered_map>

#include "internal.h"

namespace base {
namespace {

using detail::Lock;

struct Catalogue {
    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    bool ready = false;
    std::string language, forced;
    // tr() hands out pointers for ever, so texts are never freed or changed;
    // loading another catalogue only makes newer ones win.
    std::unordered_map<std::string_view, const char*> texts;
    std::vector<std::unique_ptr<char[]>> kept;  // all of them, also the replaced ones
    std::vector<std::string> files;             // of applications, for setLanguage()
};
Catalogue& catalogue()
{
    static Catalogue* c = new Catalogue;
    return *c;
}
[[maybe_unused]] Catalogue& createdBeforeMain = catalogue();

const char* keep(Catalogue& c, const std::string& text)
{
    c.kept.emplace_back(new char[text.size() + 1]);
    std::memcpy(c.kept.back().get(), text.c_str(), text.size() + 1);
    return c.kept.back().get();
}

// "English = Translation" with \n \t \\ \= \# and "\ " for a blank at the end.
bool parseEntry(std::string_view line, std::string* key, std::string* value)
{
    std::string parts[2];
    size_t solid[2] = {0, 0};                   // length up to the last non-blank
    int part = 0;
    if (!trim(line).empty() && trim(line)[0] == '#') return false;
    for (size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        if (c == '=' && part == 0) {
            part = 1;
            continue;
        }
        bool escaped = c == '\\' && i + 1 < line.size();
        if (escaped) {
            c = line[++i];
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
            else if (!std::strchr("\\=# ", c)) parts[part] += '\\';
        }
        bool blank = !escaped && (c == ' ' || c == '\t' || c == '\r');
        if (blank && parts[part].empty()) continue;
        parts[part] += c;
        if (!blank) solid[part] = parts[part].size();
    }
    parts[0].resize(solid[0]);
    parts[1].resize(solid[1]);
    if (!part || parts[0].empty() || parts[1].empty()) return false;
    *key = std::move(parts[0]);
    *value = std::move(parts[1]);
    return true;
}

bool isCode(const std::string& name)
{
    return name.size() == 2 && name[0] >= 'a' && name[0] <= 'z' && name[1] >= 'a' && name[1] <= 'z';
}

void loadFile(Catalogue& c, const std::string& file)
{
    std::string text, key, value, name = pathStem(file);
    if (isCode(name) && name != c.language) return;
    if (!readFile(file, &text, 4u << 20)) return;
    if (!utf8Valid(text)) return logError("%s is not valid UTF-8", file.c_str());
    if (startsWith(text, "\xEF\xBB\xBF")) text.erase(0, 3);
    for (const std::string& line : split(text, '\n')) {
        if (!parseEntry(line, &key, &value)) continue;
        auto it = c.texts.find(key);
        if (it != c.texts.end()) it->second = keep(c, value);
        else c.texts.emplace(std::string_view(keep(c, key), key.size()), keep(c, value));
    }
}

void prepare(Catalogue& c)              // with the mutex held
{
    if (c.ready) return;
    c.ready = true;
    c.texts.clear();
    c.language = c.forced.empty() ? Prefs("locale").get("language", "en") : c.forced;
    if (!isCode(c.language)) c.language = "en";
    std::string directory = rootPath("/System/Library/Locales/" + c.language);
    std::vector<DirEntry> entries;
    if (c.language != "en" && listDir(directory, &entries))
        for (const DirEntry& e : entries)
            if (pathExtension(e.name) == "lang") loadFile(c, e.path(directory));
    for (const std::string& file : c.files) loadFile(c, file);
}

const char* find(std::string_view text)
{
    Catalogue& c = catalogue();
    Lock lock(&c.mutex);
    prepare(c);
    auto it = c.texts.find(text);
    return it == c.texts.end() ? nullptr : it->second;
}

size_t pluralForm(const std::string& code, int64_t n)
{
    uint64_t v = n < 0 ? 0 - static_cast<uint64_t>(n) : static_cast<uint64_t>(n);
    if (code != "uk") return v == 1 ? 0 : 1;
    if (v % 10 == 1 && v % 100 != 11) return 0;
    if (v % 10 >= 2 && v % 10 <= 4 && (v % 100 < 12 || v % 100 > 14)) return 1;
    return 2;
}

// The names are data of the date format, not texts of the interface.
const char* const monthsEn[] = {"January", "February", "March", "April", "May", "June", "July",
                                "August", "September", "October", "November", "December"};
const char* const monthsUk[] = {"Січень", "Лютий", "Березень", "Квітень", "Травень", "Червень",
                                "Липень", "Серпень", "Вересень", "Жовтень", "Листопад", "Грудень"};
const char* const monthsUkOf[] = {"січня", "лютого", "березня", "квітня", "травня", "червня",
                                  "липня", "серпня", "вересня", "жовтня", "листопада", "грудня"};
const char* const monthsUkShort[] = {"січ.", "лют.", "бер.", "квіт.", "трав.", "черв.",
                                     "лип.", "серп.", "вер.", "жовт.", "лист.", "груд."};
const char* const daysEn[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
const char* const daysUk[] = {"Неділя", "Понеділок", "Вівторок", "Середа", "Четвер", "П’ятниця", "Субота"};
const char* const daysUkShort[] = {"Нд", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};

bool localTime(int64_t seconds, struct tm* out)
{
    time_t t = static_cast<time_t>(seconds);
    return localtime_r(&t, out) != nullptr;
}

// Clocks ask every second; the setting may change under them.
bool use24Hours()
{
    static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    static uint64_t checked = 0;
    static bool value = true;
    Lock lock(&mutex);
    uint64_t now = nowMs();
    if (!checked || now - checked >= 1000) {
        value = Prefs("locale").getBool("clock_24h", true);
        checked = now ? now : 1;
    }
    return value;
}

}  // namespace

const char* tr(const char* text)
{
    const char* translated = find(text);
    return translated ? translated : text;
}

std::string trn(const char* forms, int64_t n)
{
    const char* translated = find(forms);
    std::vector<std::string> list = split(translated ? translated : forms, '|');
    size_t form = std::min(pluralForm(translated ? language() : "en", n), list.size() - 1);
    std::string& text = list[form];
    size_t at = text.find("%d");
    return at == std::string::npos ? text : text.replace(at, 2, format("%lld", static_cast<long long>(n)));
}

void loadTranslations(const std::string& file)
{
    Catalogue& c = catalogue();
    Lock lock(&c.mutex);
    prepare(c);
    if (std::find(c.files.begin(), c.files.end(), file) != c.files.end()) return;
    c.files.push_back(file);
    loadFile(c, file);
}

std::string language()
{
    Catalogue& c = catalogue();
    Lock lock(&c.mutex);
    prepare(c);
    return c.language;
}

void setLanguage(const std::string& code)
{
    Catalogue& c = catalogue();
    Lock lock(&c.mutex);
    c.forced = code;
    c.ready = false;
}

std::string monthName(int month, bool standalone)
{
    if (month < 0 || month > 11) return "";
    if (language() == "uk") return standalone ? monthsUk[month] : monthsUkOf[month];
    return monthsEn[month];
}
std::string weekdayName(int day, bool shortForm)
{
    if (day < 0 || day > 6) return "";
    if (language() == "uk") return shortForm ? daysUkShort[day] : daysUk[day];
    return shortForm ? std::string(daysEn[day], 3) : daysEn[day];
}

std::string formatTime(int64_t unixSeconds, bool seconds)
{
    struct tm t;
    if (!localTime(unixSeconds, &t)) return "";
    std::string tail = seconds ? format(":%02d", t.tm_sec) : "";
    if (use24Hours()) return format("%02d:%02d", t.tm_hour, t.tm_min) + tail;
    return format("%d:%02d", (t.tm_hour + 11) % 12 + 1, t.tm_min) + tail + " " +
           (t.tm_hour < 12 ? tr("AM") : tr("PM"));
}

std::string formatDate(int64_t unixSeconds, bool withYear)
{
    struct tm t;
    if (!localTime(unixSeconds, &t)) return "";
    std::string text = format("%d %s", t.tm_mday, monthName(t.tm_mon, false).c_str());
    return withYear ? text + format(" %d", t.tm_year + 1900) : text;
}

std::string formatDateShort(int64_t unixSeconds)
{
    struct tm t, today;
    if (!localTime(unixSeconds, &t) || !localTime(time(nullptr), &today)) return "";
    auto same = [](const struct tm& a, const struct tm& b) {
        return a.tm_year == b.tm_year && a.tm_yday == b.tm_yday;
    };
    if (same(t, today)) return std::string(tr("Today")) + " " + formatTime(unixSeconds);
    // Noon minus a day is yesterday even when the clocks were changed.
    today.tm_mday--;
    today.tm_hour = 12;
    today.tm_min = today.tm_sec = 0;
    today.tm_isdst = -1;
    time_t noon = mktime(&today);
    struct tm yesterday;
    if (localTime(noon, &yesterday) && same(t, yesterday))
        return std::string(tr("Yesterday")) + " " + formatTime(unixSeconds);
    std::string month = language() == "uk" ? monthsUkShort[t.tm_mon] : std::string(monthsEn[t.tm_mon], 3);
    return format("%d %s %d", t.tm_mday, month.c_str(), t.tm_year + 1900);
}

}  // namespace base
