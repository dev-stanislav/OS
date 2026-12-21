// Tests of lib/archive.  Without arguments: everything, including cross.py, which
// compares with Python's standard library through the "tool" commands below.
#include <archive/archive.h>
#include <archive/deflate.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace archive;

static int failures;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++; \
        } \
    } while (0)

static std::string work;            // scratch directory

static std::string slurp(const std::string& path)
{
    std::string s;
    char buf[4096];
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "<missing>";
    for (size_t n; (n = fread(buf, 1, sizeof(buf), f));) s.append(buf, n);
    fclose(f);
    return s;
}
static void spit(const std::string& path, const std::string& data)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) abort();
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}
static void wipe(const std::string& path)
{
    struct stat st;
    if (path.size() < 10 || lstat(path.c_str(), &st) < 0) return;
    if (S_ISDIR(st.st_mode)) {
        chmod(path.c_str(), 0700);
        DIR* d = opendir(path.c_str());
        std::vector<std::string> names;
        while (struct dirent* e = readdir(d)) names.push_back(e->d_name);
        closedir(d);
        for (auto& n : names)
            if (n != "." && n != "..") wipe(path + "/" + n);
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}
static size_t count(const std::string& path)
{
    size_t n = 0;
    DIR* d = opendir(path.c_str());
    if (!d) return 0;
    while (struct dirent* e = readdir(d)) n += e->d_name[0] != '.';
    closedir(d);
    return n;
}
static bool present(const std::string& path)
{
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}
static uint32_t seed = 12345;
static uint32_t rnd() { return seed = seed * 1664525u + 1013904223u, seed >> 8; }
static std::string randomBytes(size_t n, unsigned range = 256)
{
    std::string s(n, 0);
    for (char& c : s) c = static_cast<char>(rnd() % range);
    return s;
}

static void testStreams()
{
    CHECK(arc_crc32(0, "123456789", 9) == 0xCBF43926);
    CHECK(arc_adler32(1, "Wikipedia", 9) == 0x11E60398);
    // Every cut of input and output must give the same result.
    std::string text = randomBytes(3000, 7) + std::string(5000, 'x') + randomBytes(2000);
    for (arc_format format : {ARC_RAW, ARC_ZLIB, ARC_GZIP}) {
        for (int level = 0; level <= 9; level++) {
            arc_deflate* d = arc_deflate_new(format, level);
            if (format == ARC_GZIP) arc_deflate_gzip_header(d, "name.txt", 1234567);
            std::string packed;
            size_t at = 0;
            for (int result = ARC_OK; result != ARC_END;) {
                uint8_t out[7];
                size_t left = std::min<size_t>(rnd() % 90, text.size() - at), before = left;
                const uint8_t* in = reinterpret_cast<const uint8_t*>(text.data()) + at;
                uint8_t* to = out;
                size_t room = 1 + rnd() % 7, had = room;
                result = arc_deflate_run(d, &in, &left, &to, &room, at + before == text.size());
                packed.append(reinterpret_cast<char*>(out), had - room);
                at += before - left;
            }
            arc_deflate_free(d);
            arc_inflate* s = arc_inflate_new(format);
            std::string back;
            const uint8_t* in = reinterpret_cast<const uint8_t*>(packed.data());
            size_t rest = packed.size();
            int result = ARC_OK;
            while (result == ARC_OK) {
                uint8_t out[11];
                size_t n = std::min<size_t>(rest, rnd() % 5), given = n;
                uint8_t* to = out;
                size_t room = 1 + rnd() % 11, had = room;
                result = arc_inflate_run(s, &in, &n, &to, &room);
                rest -= given - n;
                back.append(reinterpret_cast<char*>(out), had - room);
            }
            CHECK(result == ARC_END && back == text && arc_inflate_total(s) == text.size());
            if (format == ARC_GZIP) {
                CHECK(!strcmp(arc_inflate_name(s), "name.txt"));
                CHECK(arc_inflate_mtime(s) == 1234567);
            }
            arc_inflate_free(s);
        }
    }
    // Limits, truncation, damage.
    uint8_t *packed, *out;
    size_t n, m;
    CHECK(arc_compress(ARC_ZLIB, 9, text.data(), text.size(), &packed, &n));
    CHECK(!arc_decompress(ARC_ZLIB, packed, n, text.size() - 1, &out, &m));
    CHECK(arc_decompress(ARC_ZLIB, packed, n, text.size(), &out, &m) && m == text.size());
    free(out);
    for (size_t cut = 0; cut < n; cut += 13) CHECK(!arc_decompress(ARC_ZLIB, packed, cut, 1 << 20, &out, &m));
    for (int i = 0; i < 20000; i++) {
        std::string bad(reinterpret_cast<char*>(packed), n);
        for (uint32_t k = 0; k <= rnd() % 4; k++) bad[rnd() % n] = static_cast<char>(rnd());
        if (arc_decompress(i & 1 ? ARC_ZLIB : ARC_RAW, bad.data() + (i & 1 ? 0 : 2),
                           n - (i & 1 ? 0 : 2), 1 << 20, &out, &m))
            free(out);
    }
    for (int i = 0; i < 20000; i++) {
        std::string noise = randomBytes(rnd() % 300);
        if (arc_decompress(ARC_RAW, noise.data(), noise.size(), 1 << 20, &out, &m)) free(out);
    }
    free(packed);
}

static void testNames()
{
    std::string clean;
    CHECK(safeName("a//b/./c/", &clean) && clean == "a/b/c");
    for (const char* bad : {"", "/", "/etc/passwd", "..", "../a", "a/../b", "a/..", "a\nb", ".", "a\x7F",
                            "\xFF", "\xC0\xAF"})
        CHECK(!safeName(bad, &clean));
    CHECK(safeName("...", &clean) && safeName("a..b", &clean));
    CHECK(!safeName(std::string(300, 'a'), &clean));
    CHECK(safeLink("a/b", "../c") && safeLink("a/b", "c/d") && safeLink("b", "c"));
    CHECK(!safeLink("b", "../c") && !safeLink("a/b", "/c") && !safeLink("a/b", "../../c"));
    CHECK(!safeLink("a/b", "c/../../d") && !safeLink("a", "") && !safeLink("a/b", "c/.."));
}

static void testRoundTrip(Format format, const std::string& extension)
{
    std::string src = work + "/tree", file = work + "/round" + extension, error;
    wipe(src);
    mkdir(src.c_str(), 0755);
    mkdir((src + "/folder").c_str(), 0755);
    mkdir((src + "/empty").c_str(), 0700);
    std::string big = randomBytes(300000, 11), noise = randomBytes(100000),
                deep = "folder/" + std::string(90, 'd'), longName = deep + "/" + std::string(200, 'n');
    mkdir((src + "/" + deep).c_str(), 0755);
    spit(src + "/folder/big.txt", big);
    spit(src + "/folder/noise.bin", noise);
    spit(src + "/none", "");
    spit(src + "/" + longName, "long");
    spit(src + "/folder/Привіт.txt", "unicode");
    spit(src + "/run", "#!/bin/sh\n");
    chmod((src + "/run").c_str(), 04775);
    CHECK(symlink("big.txt", (src + "/folder/link").c_str()) == 0);

    auto w = Writer::create(file, format, &error);
    CHECK(w && w->addTree(src, "") && w->addData("extra/data", "hello", {}));
    CHECK(present(file) == false);
    CHECK(w->finish(&error));
    w.reset();
    auto r = Reader::open(file, &error);
    if (!r) printf("%s\n", error.c_str());
    CHECK(r != nullptr);
    if (!r) return;
    CHECK(r->format() == format && detect(file) == format);
    CHECK(r->singleRoot().empty() && r->test(&error));
    int i = r->find("folder/big.txt");
    std::string data;
    CHECK(i >= 0 && r->read(static_cast<size_t>(i), &data, 1 << 20, &error) && data == big);
    CHECK(!r->read(static_cast<size_t>(i), &data, 1000, &error));
    i = r->find("folder/link");
    CHECK(i >= 0 && r->entries()[static_cast<size_t>(i)].link == "big.txt");

    std::string out = work + "/out";
    wipe(out);
    ExtractOptions o;
    uint64_t seen = 0, total = 0;
    o.onProgress = [&](const Progress& p) {
        CHECK(p.bytesDone >= seen && p.bytesDone <= p.bytesTotal);
        seen = p.bytesDone;
        total = p.bytesTotal;
        return true;
    };
    bool ok = extract(*r, out, o, &error);
    if (!ok) printf("%s\n", error.c_str());
    CHECK(ok && seen == total && total == r->totalSize());
    CHECK(slurp(out + "/folder/big.txt") == big && slurp(out + "/folder/noise.bin") == noise);
    CHECK(slurp(out + "/" + longName) == "long" && slurp(out + "/none").empty());
    CHECK(slurp(out + "/folder/Привіт.txt") == "unicode" && slurp(out + "/folder/link") == big);
    CHECK(slurp(out + "/extra/data") == "hello");
    struct stat a, b;
    CHECK(stat((out + "/run").c_str(), &a) == 0 && (a.st_mode & 07777) == 0755);
    CHECK(stat((src + "/run").c_str(), &b) == 0 && a.st_mtime == b.st_mtime);
    CHECK(stat((out + "/empty").c_str(), &a) == 0 && S_ISDIR(a.st_mode));

    // Conflicts.
    o.onProgress = {};
    CHECK(!extract(*r, out, o, &error) && error.find("exists") != std::string::npos);
    spit(out + "/run", "mine");
    o.onConflict = [](const std::string&) { return Conflict::Skip; };
    CHECK(extract(*r, out, o, &error) && slurp(out + "/run") == "mine");
    o.onConflict = [](const std::string&) { return Conflict::KeepBoth; };
    o.only = {"run"};
    CHECK(extract(*r, out, o, &error) && slurp(out + "/run") == "mine" &&
          slurp(out + "/run 2") == "#!/bin/sh\n");
    o.onConflict = [](const std::string&) { return Conflict::Replace; };
    CHECK(extract(*r, out, o, &error) && slurp(out + "/run") == "#!/bin/sh\n");
    o.only = {"nothing"};
    CHECK(!extract(*r, out, o, &error));
    // Selection, and cancelling leaves nothing behind.
    wipe(out);
    o.only = {"extra"};
    CHECK(extract(*r, out, o, &error) && count(out) == 1);
    wipe(out);
    o.only.clear();
    o.onProgress = [&](const Progress& p) { return p.bytesDone < 200000; };
    CHECK(!extract(*r, out, o, &error) && error == "cancelled" && !present(out));

    // Links that exist in the destination are never followed.
    mkdir(out.c_str(), 0755);
    std::string victim = work + "/victim";
    wipe(victim);
    mkdir(victim.c_str(), 0755);
    spit(victim + "/file", "safe");
    CHECK(symlink(victim.c_str(), (out + "/folder").c_str()) == 0);
    CHECK(symlink((victim + "/file").c_str(), (out + "/run").c_str()) == 0);
    o.onProgress = {};
    CHECK(!extract(*r, out, o, &error) && count(victim) == 1);
    o.only = {"run"};
    CHECK(extract(*r, out, o, &error) && slurp(victim + "/file") == "safe" &&
          slurp(out + "/run") == "#!/bin/sh\n");

    // Damage: every outcome is fine except a crash or a file outside.
    std::string original = slurp(file), damaged = work + "/damaged" + extension;
    std::string cage = work + "/cage";
    for (int round = 0; round < 1500; round++) {
        std::string s = original;
        if (s.size() > 60000 && round % 3)      // near the headers
            s = original.substr(0, 3000) + original.substr(original.size() - 2500);
        if (round % 5 == 0) s.resize(rnd() % s.size());
        for (uint32_t k = 0; k <= rnd() % 6 && !s.empty(); k++) {
            size_t at = rnd() % 2 ? s.size() - 1 - rnd() % std::min<size_t>(s.size(), 2500)
                                  : rnd() % std::min<size_t>(s.size(), 4000);
            s[at] = static_cast<char>(rnd() % 3 ? rnd() : (rnd() & 1 ? 0xFF : 0));
        }
        spit(damaged, s);
        auto broken = Reader::open(damaged, &error);
        if (!broken) continue;
        wipe(cage);
        mkdir(cage.c_str(), 0755);
        ExtractOptions safe;
        safe.keepPartial = round & 1;
        extract(*broken, cage + "/in", safe, &error);
        CHECK(count(cage) <= 1);
    }
    CHECK(slurp(victim + "/file") == "safe");
    wipe(cage);
    unlink(damaged.c_str());
}

static void testWriterFailures()
{
    std::string error, file = work + "/fail.zip";
    {
        auto w = Writer::create(file, Format::Zip, &error);
        CHECK(!w->addData("../x", "1", {}) && !w->finish(&error));
        CHECK(error.find("..") != std::string::npos);
    }
    CHECK(!present(file));
    {
        auto w = Writer::create(file, Format::TarGz, &error);
        CHECK(!w->addFile("a", work + "/does-not-exist"));
    }
    CHECK(!present(file));
    {   // cancelled by the progress function
        spit(work + "/large", randomBytes(500000));
        auto w = Writer::create(file, Format::Zip, &error);
        w->onProgress = [](const Progress& p) { return p.bytesDone < 100000; };
        CHECK(!w->addTree(work + "/large", "large") && !w->finish(&error) && error == "cancelled");
    }
    CHECK(!present(file));
    CHECK(!Writer::create("/nonexistent/x.zip", Format::Zip, &error));
    CHECK(!Reader::open(work, &error) && !Reader::open(work + "/large", &error));
}

// --- Commands for cross.py ------------------------------------------------------------
int zip_main(int argc, char** argv);
int unzip_main(int argc, char** argv);
extern "C" int gzip_main(int argc, char** argv);
extern "C" int gunzip_main(int argc, char** argv);
static int tool(int argc, char** argv)
{
    std::string command = argv[0], error;
    struct { const char* name; int (*run)(int, char**); } commands[] = {
        {"zip", zip_main}, {"unzip", unzip_main}, {"gzip", gzip_main}, {"gunzip", gunzip_main}};
    for (const auto& c : commands)
        if (command == c.name) return c.run(argc, argv);
    if (command == "pack" && argc == 4) {           // pack FORMAT TREE OUT
        std::string f = argv[1];
        auto w = Writer::create(argv[3], f == "zip" ? Format::Zip : f == "tar" ? Format::Tar : Format::TarGz,
                                &error);
        if (w && w->addTree(argv[2], "") && w->finish(&error)) return 0;
        printf("%s\n", w ? w->error().c_str() : error.c_str());
        return 1;
    }
    if (command == "deflate" || command == "inflate") {     // FORMAT [LEVEL] < in > out
        std::string in;
        char buf[4096];
        for (size_t n; (n = fread(buf, 1, sizeof(buf), stdin));) in.append(buf, n);
        uint8_t* out;
        size_t size;
        arc_format format = static_cast<arc_format>(atoi(argv[1]));
        if (command == "deflate" ? !arc_compress(format, atoi(argv[2]), in.data(), in.size(), &out, &size)
                                 : !arc_decompress(format, in.data(), in.size(), 1 << 28, &out, &size))
            return 1;
        fwrite(out, 1, size, stdout);
        free(out);
        return 0;
    }
    if (argc < 2) return 2;
    auto r = Reader::open(argv[1], &error);
    if (!r) {
        printf("%s\n", error.c_str());
        return 1;
    }
    if (command == "list") {
        for (const Entry& e : r->entries())
            printf("%d %llu %o %lld %s %s\n", e.type, static_cast<unsigned long long>(e.size), e.mode,
                   static_cast<long long>(e.mtime), e.name.c_str(), e.link.c_str());
        return 0;
    }
    ExtractOptions o;
    bool ok = command == "test" ? r->test(&error) : extract(*r, argv[2], o, &error);
    if (!ok) printf("%s\n", error.c_str());
    return !ok;
}

int main(int argc, char** argv)
{
    if (argc > 1 && argv[1][0] != '-') return tool(argc - 1, argv + 1);
    char scratch[200];
    const char* base = getenv("TMPDIR");
    snprintf(scratch, sizeof(scratch), "%s/archive-test-XXXXXX", base ? base : "/tmp");
    if (!mkdtemp(scratch)) return 1;
    work = scratch;
    testStreams();
    testNames();
    testRoundTrip(Format::Zip, ".zip");
    testRoundTrip(Format::Tar, ".tar");
    testRoundTrip(Format::TarGz, ".tar.gz");
    testWriterFailures();
    std::string command = std::string("python3 tests/host/archive/");
    std::string rest = std::string(" ") + argv[0] + " " + work;
    CHECK(system((command + "cross.py" + rest).c_str()) == 0);
    CHECK(system((command + "commands.py" + rest).c_str()) == 0);
    wipe(work);
    printf(failures ? "%d checks failed\n" : "archive: all tests passed\n", failures);
    return failures != 0;
}
