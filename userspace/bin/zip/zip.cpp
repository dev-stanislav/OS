// zip: creates an archive.  The kind follows the name: .zip, .tar, .tar.gz, .tgz.
#include <archive/archive.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

static void usage(FILE* f)
{
    fputs("usage: zip [-q] [-0 ... -9] archive file ...\n"
          "  -q        only print errors\n"
          "  -0 -9     no compression ... smallest result (default 6)\n"
          "Folders are added with their contents.  The name of the archive selects the\n"
          "format: .zip, .tar, .tar.gz or .tgz.  An existing archive is replaced.\n", f);
}
static bool endsWith(const std::string& s, const char* end)
{
    size_t n = strlen(end);
    return s.size() > n && s.compare(s.size() - n, n, end) == 0;
}

int main(int argc, char** argv)
{
    int level = -1, c;
    bool quiet = false;
    while ((c = getopt(argc, argv, "qhr0123456789")) != -1) {
        if (c == 'q') quiet = true;
        else if (c >= '0' && c <= '9') level = c - '0';
        else if (c == 'h') return usage(stdout), 0;
        else if (c != 'r') return usage(stderr), 2;     // -r is the only behaviour
    }
    if (argc - optind < 2) return usage(stderr), 2;
    std::string path = argv[optind], error;
    archive::Format format = archive::Format::Zip;
    if (endsWith(path, ".tar")) format = archive::Format::Tar;
    else if (endsWith(path, ".tar.gz") || endsWith(path, ".tgz")) format = archive::Format::TarGz;
    else if (!endsWith(path, ".zip") && path.find('.', path.rfind('/') + 1) == std::string::npos)
        path += ".zip";

    auto writer = archive::Writer::create(path, format, &error, level);
    if (!writer) return fprintf(stderr, "zip: %s\n", error.c_str()), 1;
    std::string last;
    writer->onProgress = [&](const archive::Progress& p) {
        if (!quiet && p.current != last) printf("  %s\n", p.current.c_str());
        last = p.current;
        return true;
    };
    for (int i = optind + 1; i < argc; i++) {
        // Stored without "/", "./" and "../" in front.
        std::string source = argv[i], name;
        while (source.size() > 1 && source.back() == '/') source.pop_back();
        for (size_t at = 0; at <= source.size();) {
            size_t slash = std::min(source.find('/', at), source.size());
            std::string part = source.substr(at, slash - at);
            at = slash + 1;
            if (part == "..") name.clear();
            else if (!part.empty() && part != ".") name += (name.empty() ? "" : "/") + part;
        }
        if (!writer->addTree(source, name)) break;
    }
    if (!writer->finish(&error)) return fprintf(stderr, "zip: %s\n", error.c_str()), 1;
    struct stat st;
    if (!quiet && stat(path.c_str(), &st) == 0)
        printf("%s: %lld bytes\n", path.c_str(), static_cast<long long>(st.st_size));
    return 0;
}
