#include "test.h"

#include <base/files.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <base/system.h>

#include <ctime>
#include <unistd.h>

using namespace base;

TEST(tr_catalogue)
{
    put(testRoot + "/System/Library/Locales/uk/test.lang",
        "# comment\nOpen = Відкрити\nA \\= b = А \\= б\nLine\\nbreak = Рядок\\nдва\nno separator\nEmpty =\n"
        "%d file|%d files = %d файл|%d файли|%d файлів\nTail\\  = Хвіст\\ \n\\# sign = знак\n");
    setLanguage("en");
    EQ(std::string(tr("Open")), "Open");
    EQ(trn("%d file|%d files", 1), "1 file");
    EQ(trn("%d file|%d files", 21), "21 files");
    const char* before = tr("Open");
    setLanguage("uk");
    EQ(language(), "uk");
    EQ(std::string(tr("Open")), "Відкрити");
    EQ(std::string(before), "Open");
    EQ(std::string(tr("A = b")), "А = б");
    EQ(std::string(tr("Line\nbreak")), "Рядок\nдва");
    EQ(std::string(tr("Tail ")), "Хвіст ");
    EQ(std::string(tr("# sign")), "знак");
    EQ(std::string(tr("Empty")), "Empty");
    EQ(std::string(tr("unknown %s")), "unknown %s");
    const char* forms[] = {"0 файлів", "1 файл", "2 файли", "5 файлів", "11 файлів", "12 файлів", "14 файлів",
                           "21 файл", "22 файли", "25 файлів", "111 файлів", "101 файл"};
    int numbers[] = {0, 1, 2, 5, 11, 12, 14, 21, 22, 25, 111, 101};
    for (int i = 0; i < 12; i++) EQ(trn("%d file|%d files", numbers[i]), forms[i]);
    EQ(trn("%d cat|%d cats", 21), "21 cats");       // not translated: English rules

    put(testRoot + "/app/uk.lang", "Open = Розкрити\nOnly here = Лише тут\n");
    loadTranslations(testRoot + "/app/uk.lang");
    EQ(std::string(tr("Open")), "Розкрити");
    setLanguage("en");
    EQ(std::string(tr("Only here")), "Only here");
    setLanguage("");                                // back to the setting
    EQ(language(), "en");
    Prefs("locale").set("language", "uk");
    setLanguage("");
    EQ(language(), "uk");
    Prefs("locale").set("language", "../../x");
    setLanguage("");
    EQ(language(), "en");
    Prefs("locale").remove("language");
    setLanguage("en");
}

TEST(tr_dates)
{
    int64_t t = 1797861905;                         // 2026-12-21 14:05:05 UTC
    setLanguage("en");
    EQ(formatDate(t), "21 December 2026");
    EQ(formatDate(t, false), "21 December");
    EQ(formatDateShort(t - 86400 * 400), "16 Nov 2025");
    EQ(formatTime(t), "14:05");
    EQ(formatTime(t, true), "14:05:05");
    EQ(weekdayName(1), "Monday");
    EQ(weekdayName(1, true), "Mon");
    setLanguage("uk");
    EQ(formatDate(t), "21 грудня 2026");
    EQ(monthName(11), "Грудень");
    EQ(monthName(11, false), "грудня");
    EQ(monthName(12), "");
    EQ(weekdayName(5), "П’ятниця");
    EQ(weekdayName(-1), "");
    EQ(formatDateShort(t - 86400 * 400), "16 лист. 2025");
    setLanguage("en");
    int64_t now = time(nullptr);
    EQ(formatDateShort(now), "Today " + formatTime(now));
    EQ(formatDateShort(now - 86400), "Yesterday " + formatTime(now - 86400));
    CHECK(!startsWith(formatDateShort(now + 86400), "Today"));
    Prefs("locale").set("clock_24h", false);
    usleep(1100000);                                // the setting is cached for a second
    EQ(formatTime(t), "2:05 PM");
    EQ(formatTime(t - 14 * 3600), "12:05 AM");
    Prefs("locale").set("clock_24h", true);
}

// Every text of lib/base and authd is in the real catalogue, with the same
// conversions in the same order.
static std::string conversions(const std::string& text)
{
    std::string out;
    for (size_t i = 0; i + 1 < text.size(); i++)
        if (text[i] == '%') out += text[++i];
    return out;
}
TEST(tr_system_catalogue)
{
    std::string copy = testRoot + "/System/Library/Locales/uk/system.lang";
    put(copy, slurp("assets/dist/Locales/uk/system.lang"));     // runs in the repository
    setLanguage("uk");
    int texts = 0;
    for (const char* directory : {"lib/base", "services/authd"}) {
        std::vector<DirEntry> files;
        listDir(directory, &files);
        for (const DirEntry& file : files) {
            if (pathExtension(file.name) != "cpp") continue;
            std::string source = slurp(file.path(directory));
            for (const char* call : {"tr(\"", "trn(\"", "TEXT(\""}) {
                size_t length = std::string(call).size();
                for (size_t at = 0; (at = source.find(call, at)) != std::string::npos; at += length) {
                    std::string key = source.substr(at + length, source.find('"', at + length) - at - length);
                    if (key == "%s: %s") continue;
                    std::string translated = tr(key.c_str());
                    if (translated == key) fail(__FILE__, __LINE__, "not translated: " + key);
                    if (call[2] == '(' || call[0] == 'T') EQ(conversions(translated), conversions(key));
                    texts++;
                }
            }
        }
    }
    CHECK(texts > 50);
    std::string types = slurp("lib/base/filetypes.cpp");
    int descriptions = 0;
    for (const std::string& line : split(types, '\n')) {
        std::vector<std::string> parts = split(line, '"');
        size_t which = startsWith(line, "    {\"") && parts.size() == 11 ? 5 : contains(line, "make(\"") && parts.size() == 9 ? 3 : 0;
        if (!which) continue;
        descriptions++;
        if (tr(parts[which].c_str()) == parts[which]) fail(__FILE__, __LINE__, "not translated: " + parts[which]);
    }
    CHECK(descriptions > 100);
    EQ(humanSize(1536), "1,5 КБ");
    EQ(humanSize(3), "3 байти");
    setLanguage("en");
}
