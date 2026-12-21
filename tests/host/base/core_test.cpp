#include "test.h"

#include <base/files.h>
#include <base/json.h>
#include <base/strings.h>
#include <base/system.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>

#include <csignal>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace base;

TEST(strings_basic)
{
    EQ(format("%s-%d", "a", 5), "a-5");
    EQ(format("%s", std::string(5000, 'x').c_str()).size(), size_t{5000});
    EQ(join(split("a,,b", ','), "|"), "a||b");
    EQ(join(split("a,,b,", ',', false), "|"), "a|b");
    EQ(split("", ',').size(), size_t{1});
    EQ(split("", ',', false).size(), size_t{0});
    EQ(trim(" \t a b \r\n"), "a b");
    EQ(trim("   "), "");
    CHECK(startsWith("abc", "ab") && !startsWith("a", "ab"));
    CHECK(endsWith("abc", "bc") && !endsWith("c", "bc") && endsWith("x", ""));
    EQ(replaceAll("aXbXX", "X", "--"), "a--b----");
    EQ(replaceAll("abc", "", "z"), "abc");
    EQ(hex("\x01\xff", 2), "01ff");
    std::string secret = "password";
    wipe(&secret);
    EQ(secret, "");
}

TEST(strings_unicode)
{
    EQ(lower("ПРИВІТ Їжак ҐЄ Éa ŽŸ Ω"), "привіт їжак ґє éa žÿ ω");
    EQ(lower("Ab\xff" "C"), "ab\xff" "c");
    CHECK(matches("Мої Документи", "докУ"));
    CHECK(matches("anything", ""));
    CHECK(!matches("abc", "abd"));
    EQ(utf8Length("їжа"), size_t{3});
    CHECK(utf8Valid("їжа € 😀 \xEF\xBF\xBD"));
    for (const char* bad : {"\xff", "\xC0\x80", "\xE0\x80\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xD0", "a\x80"})
        CHECK(!utf8Valid(bad));
}

TEST(strings_natural_order)
{
    std::vector<std::string> names = {"file10", "File9", "file 1", "яблуко", "ґанок", "гора", "дім",
                                      "їжак", "іграшка", "йод", "ива", "éclair", "eel", "file09", "zebra"};
    std::sort(names.begin(), names.end(), [](auto& a, auto& b) { return naturalCompare(a, b) < 0; });
    EQ(join(names, " "), "eel éclair file 1 File9 file09 file10 zebra гора ґанок дім ива іграшка їжак йод яблуко");
    EQ(naturalCompare("a", "a"), 0);
    CHECK(naturalCompare("a", "A") != 0 && naturalCompare("a", "A") == -naturalCompare("A", "a"));
    CHECK(naturalCompare("x99999999999999999999998", "x99999999999999999999999") < 0);
    CHECK(naturalCompare("1.2", "1.10") < 0);
}

TEST(strings_numbers)
{
    int64_t i;
    CHECK(parseInt("-9223372036854775808", &i) && i == INT64_MIN);
    CHECK(parseInt("+9223372036854775807", &i) && i == INT64_MAX);
    CHECK(!parseInt("9223372036854775808", &i));
    CHECK(!parseInt("", &i) && !parseInt("-", &i) && !parseInt("1 ", &i) && !parseInt("0x1", &i));
    double d;
    CHECK(parseDouble("1.5e3", &d) && d == 1500);
    CHECK(!parseDouble("nan", &d) && !parseDouble("inf", &d) && !parseDouble("0x10", &d));
    CHECK(!parseDouble("1e999", &d) && !parseDouble("1.5x", &d) && !parseDouble("", &d) && !parseDouble("e", &d));
    EQ(humanSize(0), "0 bytes");
    EQ(humanSize(1), "1 byte");
    EQ(humanSize(1023), "1023 bytes");
    EQ(humanSize(1024), "1 KB");
    EQ(humanSize(1536), "1.5 KB");
    EQ(humanSize(1048575), "1 MB");
    EQ(humanSize(1468006), "1.4 MB");
    EQ(humanSize(512ull << 20), "512 MB");
    EQ(humanSize(UINT64_MAX), "16 EB");
    EQ(percentEncode("/a b/ї?"), "/a%20b/%D1%97%3F");
    EQ(percentDecode("a%20b%zz%4"), "a b%zz%4");
    EQ(percentDecode(percentEncode("ї%/", "")), "ї%/");
}

TEST(paths)
{
    EQ(pathJoin("/a", "b"), "/a/b");
    EQ(pathJoin("/a/", "b"), "/a/b");
    EQ(pathJoin("/a", "/b"), "/b");
    EQ(pathJoin("", "b"), "b");
    EQ(pathParent("/a/b"), "/a");
    EQ(pathParent("/a/b/"), "/a");
    EQ(pathParent("/a"), "/");
    EQ(pathParent("/"), "/");
    EQ(pathParent("a"), ".");
    EQ(pathName("/a/b.txt"), "b.txt");
    EQ(pathName("/a/b/"), "b");
    EQ(pathName("/"), "/");
    EQ(pathStem("/a/b.txt"), "b");
    EQ(pathStem(".bashrc"), ".bashrc");
    EQ(pathExtension("/a.d/b"), "");
    EQ(pathExtension("X.TXT"), "txt");
    EQ(pathExtension(".bashrc"), "");
    EQ(pathNormalize("/a/./b/../../c//d/"), "/c/d");
    EQ(pathNormalize("/../.."), "/");
    EQ(pathNormalize("../a/../b"), "../b");
    EQ(pathNormalize("a/.."), ".");
    EQ(pathDisplay(homeDir() + "/x"), "~/x");
    EQ(pathDisplay(homeDir() + "other"), homeDir() + "other");
    EQ(rootPath("/System"), testRoot + "/System");
    EQ(rootPath(rootPath("/System")), testRoot + "/System");
    EQ(rootPath("relative"), "relative");
    EQ(userDir("Desktop"), testRoot + "/Users/ann/Desktop");
    CHECK(isDirectory(appDataDir("tests")));
}

TEST(files_whole)
{
    std::string dir = testRoot + "/files", path = dir + "/a.txt", text;
    CHECK(!writeFile(path, "x") && errno == ENOENT);
    CHECK(makeDirs(dir + "/x/y") && makeDirs(dir + "/x/y"));
    CHECK(writeFile(path, "one"));
    CHECK(!makeDirs(path + "/sub") && errno == ENOTDIR);
    chmod(path.c_str(), 0751);
    CHECK(writeFile(path, "two"));
    struct stat st;
    stat(path.c_str(), &st);
    EQ(static_cast<int>(st.st_mode & 07777), 0751);
    CHECK(readFile(path, &text));
    EQ(text, "two");
    CHECK(!readFile(path, &text, 2) && errno == EFBIG && text.empty());
    CHECK(readFile(path, &text, 3));
    CHECK(!readFile(dir, &text) && errno == EISDIR);
    CHECK(!writeFile(dir, "x") && errno == EISDIR);
    CHECK(readFile("/proc/self/status", &text) && contains(text, "Name:"));
    std::string big(300000, 'q');
    CHECK(writeFile(path, big) && readFile(path, &text) && text == big);

    // A link keeps pointing at the file that was changed.
    symlink("a.txt", (dir + "/link").c_str());
    CHECK(writeFile(dir + "/link", "three"));
    EQ(slurp(path), "three");
    lstat((dir + "/link").c_str(), &st);
    CHECK(S_ISLNK(st.st_mode));

    mkdir((dir + "/sub").c_str(), 0755);
    symlink("sub", (dir + "/dirlink").c_str());
    put(dir + "/.hidden", "");
    put(dir + "/a10.txt", "");
    put(dir + "/a9.txt", "");
    std::vector<DirEntry> list;
    CHECK(listDir(dir, &list));
    std::string names;
    for (const DirEntry& e : list) names += e.name + (e.link ? "@" : "") + (e.directory ? "/ " : " ");
    EQ(names, "dirlink@/ sub/ x/ a.txt a9.txt a10.txt link@ ");
    CHECK(listDir(dir, &list, true, false) && list.size() == 8 && list[0].name == ".hidden");
    CHECK(!listDir(path, &list) && !listDir(dir + "/missing", &list) && list.empty());
}

// Kill a writer at random moments: the file is always one of the two versions.
TEST(files_crash_safety)
{
    std::string path = testRoot + "/crash/file", a(70000, 'a'), b(90000, 'b');
    put(path, a);
    for (int round = 0; round < 40; round++) {
        pid_t pid = fork();
        if (!pid) {
            for (;;) writeFile(path, a), writeFile(path, b);
        }
        usleep(static_cast<useconds_t>(1000 + rand() % 6000));
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        std::string text = slurp(path);
        CHECK(text == a || text == b);
    }
}

TEST(json_values)
{
    Json v;
    std::string error;
    CHECK(Json::parse(R"( {"a": [1, -2.5e2, true, null, "x\u0457\ud83d\ude00\n\/"], "b": {}, "a2": 0} )", &v, &error));
    EQ(v["a"].size(), size_t{5});
    EQ(v["a"].items()[1].asNumber(), -250.0);
    EQ(v["a"].items()[4].asString(), "xї😀\n/");
    EQ(v.dump(), "{\"a\":[1,-250,true,null,\"xї😀\\n/\"],\"b\":{},\"a2\":0}");
    CHECK(v["missing"].isNull() && v["missing"]["deeper"].isNull() && !v.has("missing"));
    CHECK(v["b"].isObject() && v.has("b"));
    EQ(v["a"].asInt(7), int64_t{7});
    EQ(v["a2"].asString("def"), "def");
    CHECK(Json::parse("{\"k\":1,\"k\":2}", &v));
    EQ(v["k"].asInt(), int64_t{2});
    v.erase("k");
    CHECK(!v.has("k"));
    v.set("n", 0.1);
    v.set("n2", size_t{5});
    v.set("n", 1.0 / 3);
    EQ(v.dump(), "{\"n\":0.3333333333333333,\"n2\":5}");
    v.wipe();
    CHECK(v.isNull());
    v.push("a");
    v.push(1);
    EQ(v.dump(true), "[\n  \"a\",\n  1\n]\n");
    EQ(v.strings().size(), size_t{1});
    EQ(Json(NAN).dump(), "null");
    EQ(Json(std::string("\x01\xff\"\\")).dump(), "\"\\u0001\xEF\xBF\xBD\\\"\\\\\"");
    EQ(Json(1e300).asInt(3), int64_t{3});
    EQ(Json(int64_t{1} << 53).asInt(), int64_t{1} << 53);
}

TEST(json_strict)
{
    Json v = "untouched";
    std::string error;
    for (const char* bad : {"", " ", "{", "[", "[1,]", "{\"a\":1,}", "{a:1}", "'x'", "01", "1.", ".5", "+1", "-",
                            "1e", "nul", "truex", "\"", "\"\\x\"", "\"\\u12\"", "\"\\ud800\"", "\"\\udc00\"",
                            "\"\\ud800\\u0041\"", "\"\n\"", "\"\xff\"", "1 2", "[1 2]", "{\"a\" 1}", "1e999", "NaN"}) {
        error.clear();
        if (Json::parse(bad, &v, &error)) fail(__FILE__, __LINE__, std::string("accepted: ") + bad);
        CHECK(!error.empty());
    }
    EQ(v.asString(), "untouched");
    CHECK(!Json::parse("{\n\"a\": 1,\n\"b\": x}", &v, &error));
    EQ(error, "line 3: unexpected character");
    CHECK(Json::parse(std::string(100, '[') + std::string(100, ']'), &v));
    CHECK(!Json::parse(std::string(101, '[') + std::string(101, ']'), &v, &error));
    CHECK(!Json::parse(std::string(1000000, '['), &v));
}

TEST(json_fuzz)
{
    const std::string seeds[] = {
        R"({"op":"user_add","name":"ann","list":[1,2,{"x":null}],"t":true,"f":-1.5e-3})",
        R"(["\u0041\ud83d\ude00\\",[[[[]]]],{"":{"":""}},0,"їжа"])",
    };
    const char* tokens[] = {"{", "}", "[", "]", "\"", "\\u", ",", ":", "-", "e", "1", "\xff", "\\", "null", "\xD0"};
    srand(42);
    int accepted = 0;
    for (int i = 0; i < 60000; i++) {
        std::string text = seeds[rand() % 2];
        for (int k = rand() % 4; k >= 0; k--) {
            size_t at = static_cast<size_t>(rand()) % (text.size() + 1);
            switch (rand() % 4) {
            case 0: text.insert(at, tokens[rand() % 15]); break;
            case 1: text.erase(at, static_cast<size_t>(rand() % 6)); break;
            case 2: if (at < text.size()) text[at] = static_cast<char>(rand()); break;
            case 3: text.resize(at); break;
            }
        }
        Json v, again;
        std::string error;
        if (!Json::parse(text, &v, &error)) {
            CHECK(!error.empty());
            continue;
        }
        accepted++;
        std::string dumped = v.dump();
        CHECK(Json::parse(dumped, &again) && again.dump() == dumped);
        CHECK(Json::parse(v.dump(true), &again) && again.dump() == dumped);
    }
    CHECK(accepted > 100);
}

TEST(commands)
{
    CommandResult r = runCommand({"sh", "-c", "echo out; echo err >&2; exit 3"});
    EQ(r.status, 3);
    EQ(r.output, "out\nerr\n");
    CommandOptions o;
    o.splitErrors = true;
    o.input = std::string(500000, 'z');
    o.directory = testRoot;
    int chunks = 0;
    o.onOutput = [&](const std::string&) { chunks++; };
    r = runCommand({"sh", "-c", "pwd; wc -c; echo bad >&2"}, o);
    EQ(r.status, 0);
    EQ(r.output, testRoot + "\n500000\n");
    EQ(r.errors, "bad\n");
    CHECK(chunks > 0);

    r = runCommand({"true"}, o);                    // does not read its input
    EQ(r.status, 0);
    r = runCommand({"no-such-program"});
    EQ(r.status, -1);
    CHECK(contains(r.output, "no-such-program"));
    r = runCommand({});
    EQ(r.status, -1);
    put(testRoot + "/noexec", "text", 0755);
    r = runCommand({testRoot + "/noexec"});
    EQ(r.status, -1);

    CommandOptions quick;
    quick.timeoutMs = 200;
    uint64_t start = nowMs();
    r = runCommand({"sh", "-c", "echo begin; sleep 30 & sleep 30"}, quick);
    EQ(r.status, 128 + SIGKILL);
    EQ(r.output, "begin\n");
    CHECK(nowMs() - start < 3000);
    start = nowMs();
    r = runCommand({"sh", "-c", "sleep 3 & echo done"});    // a background child holds the pipe
    EQ(r.output, "done\n");
    CHECK(nowMs() - start < 1500);

    CommandOptions limited;
    limited.outputLimit = 1000;
    r = runCommand({"sh", "-c", "head -c 3000000 /dev/zero"}, limited);
    EQ(r.output.size(), size_t{1000});
    EQ(r.status, 0);
}

TEST(users)
{
    put(testRoot + "/System/Config/passwd",
        "root:x:0:0:Administrator:/:/System/Commands/sh\n"
        "broken line\nbad:x:zz:1::/:/x\n"
        "ann:x:1000:100:Ann Example,room 5:/Users/ann:/System/Commands/sh\n"
        "bob:x:1001:100::/Users/bob:/System/Commands/sh\n"
        "nobody:x:65534:65534:Nobody:/:/x\n");
    put(testRoot + "/System/Config/group", "wheel:x:0:root,ann\nusers:x:100:\n");
    std::vector<UserInfo> list = systemUsers();
    EQ(list.size(), size_t{2});
    if (list.size() != 2) return;
    EQ(list[0].fullName, "Ann Example");
    EQ(list[0].home, testRoot + "/Users/ann");
    CHECK(list[0].admin && !list[1].admin);
    EQ(list[1].fullName, "bob");
    EQ(static_cast<int>(currentUser().uid), static_cast<int>(getuid()));
}
