// unzip: lists, tests and unpacks ZIP, TAR, .tar.gz and .gz files.
#include <archive/archive.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

#include <unistd.h>

using namespace archive;

static void usage(FILE* f)
{
    fputs("usage: unzip [-l | -t | -p] [-qojn] [-d folder] archive [name ...]\n"
          "  -l         list the contents\n"
          "  -t         test the checksums\n"
          "  -p         write files to standard output\n"
          "  -d folder  unpack there (default: the current folder)\n"
          "  -o, -n     overwrite or keep existing files without asking\n"
          "  -j         ignore the folders in the archive\n"
          "  -q         only print errors\n"
          "Reads ZIP, TAR, .tar.gz and .gz files.  Names select files or folders.\n", f);
}
static int fail(const std::string& error)
{
    fprintf(stderr, "unzip: %s\n", error.c_str());
    return 1;
}

static void list(const Reader& r)
{
    printf("%12s  %-16s  %-10s  %s\n", "Size", "Modified", "Mode", "Name");
    for (const Entry& e : r.entries()) {
        char when[32] = "";
        time_t t = static_cast<time_t>(e.mtime);
        struct tm tm;
        if (e.mtime && localtime_r(&t, &tm)) strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tm);
        char mode[11] = "----------";
        mode[0] = "-dlhs"[e.type];
        for (int i = 0; i < 9; i++)
            if (e.mode >> (8 - i) & 1) mode[1 + i] = "rwxrwxrwx"[i];
        std::string name = e.name;
        for (char& c : name)
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) c = '?';     // terminal codes
        printf("%12llu  %-16s  %-10s  %s%s%s%s\n", static_cast<unsigned long long>(e.size), when,
               e.mode ? mode : "", name.c_str(), e.type == Entry::Directory ? "/" : "",
               e.link.empty() ? "" : " -> ", e.link.c_str());
    }
    printf("%12llu  %zu entries, %s\n", static_cast<unsigned long long>(r.totalSize()),
           r.entries().size(), formatName(r.format()));
}

int main(int argc, char** argv)
{
    int c, mode = 'x';
    bool quiet = false;
    std::string directory = ".", error;
    ExtractOptions options;
    Conflict always = Conflict::Fail;
    while ((c = getopt(argc, argv, "ltpqojnd:h")) != -1) {
        switch (c) {
        case 'l': case 't': case 'p': mode = c; break;
        case 'q': quiet = true; break;
        case 'o': always = Conflict::Replace; break;
        case 'n': always = Conflict::Skip; break;
        case 'j': options.flat = true; break;
        case 'd': directory = optarg; break;
        case 'h': usage(stdout); return 0;
        default: usage(stderr); return 2;
        }
    }
    if (optind == argc) return usage(stderr), 2;
    auto reader = Reader::open(argv[optind], &error);
    if (!reader) return fail(error);
    for (int i = optind + 1; i < argc; i++) options.only.push_back(argv[i]);

    if (mode == 'l') return list(*reader), 0;
    if (mode == 't') {
        if (!reader->test(&error)) return fail(error);
        if (!quiet) printf("%s: no errors in %zu entries\n", argv[optind], reader->entries().size());
        return 0;
    }
    if (mode == 'p') {
        const auto& entries = reader->entries();
        for (size_t i = 0; i < entries.size(); i++) {
            const std::string& name = entries[i].name;
            bool wanted = options.only.empty() ||
                          std::find(options.only.begin(), options.only.end(), name) != options.only.end();
            if (entries[i].type != Entry::File || !wanted) continue;
            if (!reader->read(i, [](const void* data, size_t n) { return fwrite(data, 1, n, stdout) == n; },
                              &error))
                return fail(error);
        }
        return fflush(stdout) == 0 ? 0 : fail("cannot write");
    }

    bool ask = isatty(STDIN_FILENO);
    options.onConflict = [&](const std::string& path) {
        if (always != Conflict::Fail || !ask) return always;
        for (;;) {
            char answer[16];
            printf("%s exists. [r]eplace, [s]kip, keep [b]oth, replace [a]ll, skip a[l]l, [c]ancel? ",
                   path.c_str());
            fflush(stdout);
            if (!fgets(answer, sizeof(answer), stdin)) return Conflict::Cancel;
            switch (answer[0]) {
            case 'r': return Conflict::Replace;
            case 's': return Conflict::Skip;
            case 'b': return Conflict::KeepBoth;
            case 'a': return always = Conflict::Replace;
            case 'l': return always = Conflict::Skip;
            case 'c': return Conflict::Cancel;
            default: break;
            }
        }
    };
    std::string last;
    options.onProgress = [&](const Progress& p) {
        if (!quiet && !p.current.empty() && p.current != last) printf("  %s\n", p.current.c_str());
        last = p.current;
        return true;
    };
    if (!extract(*reader, directory, options, &error)) return fail(error);
    return 0;
}
