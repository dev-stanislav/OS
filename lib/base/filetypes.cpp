// File types: by extension first, then by content.
#include <base/apps.h>
#include <base/files.h>
#include <base/strings.h>
#include <base/system.h>

#include <fcntl.h>
#include <minios.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

#include "internal.h"

namespace base {
namespace {

struct Known {
    const char* extensions;     // separated by blanks
    const char* mime;
    const char* description;    // English, a key for tr()
    const char* icon;
    const char* kind;
};

const Known kTypes[] = {
    // Text
    {"txt text", "text/plain", "Plain text document", "files/text", "text"},
    {"md markdown mdown", "text/markdown", "Markdown document", "files/text", "text"},
    {"rst", "text/x-rst", "reStructuredText document", "files/text", "text"},
    {"log", "text/x-log", "Log file", "files/text", "text"},
    {"csv", "text/csv", "Table (CSV)", "files/text", "text"},
    {"tsv", "text/tab-separated-values", "Table (TSV)", "files/text", "text"},
    {"srt vtt", "text/x-subtitles", "Subtitles", "files/text", "text"},
    {"diff patch", "text/x-diff", "Differences between files", "files/code", "code"},
    {"tex", "text/x-tex", "TeX document", "files/text", "text"},
    // Configuration
    {"conf cfg ini properties", "text/x-config", "Configuration file", "files/config", "text"},
    {"toml", "text/x-toml", "TOML configuration", "files/config", "text"},
    {"yaml yml", "text/x-yaml", "YAML configuration", "files/config", "text"},
    {"json jsonl", "application/json", "JSON data", "files/config", "code"},
    {"xml xsl xsd", "text/xml", "XML data", "files/code", "code"},
    {"lang po", "text/x-translations", "Translations", "files/config", "text"},
    {"desktop service", "text/x-config", "Configuration file", "files/config", "text"},
    // Source code
    {"c", "text/x-c", "C source code", "files/code", "code"},
    {"h", "text/x-c-header", "C header", "files/code", "code"},
    {"cpp cc cxx", "text/x-c++", "C++ source code", "files/code", "code"},
    {"hpp hh hxx", "text/x-c++-header", "C++ header", "files/code", "code"},
    {"asm s", "text/x-asm", "Assembly source code", "files/code", "code"},
    {"ld", "text/x-linker-script", "Linker script", "files/code", "code"},
    {"mk mak cmake", "text/x-makefile", "Build script", "files/code", "code"},
    {"py pyw", "text/x-python", "Python program", "files/code", "code"},
    {"js mjs cjs", "text/javascript", "JavaScript program", "files/code", "code"},
    {"ts tsx jsx", "text/typescript", "TypeScript program", "files/code", "code"},
    {"html htm xhtml", "text/html", "Web page", "files/code", "code"},
    {"css scss less", "text/css", "Style sheet", "files/code", "code"},
    {"sh bash zsh", "text/x-shellscript", "Shell script", "files/code", "code"},
    {"java", "text/x-java", "Java source code", "files/code", "code"},
    {"kt kts", "text/x-kotlin", "Kotlin source code", "files/code", "code"},
    {"swift", "text/x-swift", "Swift source code", "files/code", "code"},
    {"rs", "text/x-rust", "Rust source code", "files/code", "code"},
    {"go", "text/x-go", "Go source code", "files/code", "code"},
    {"rb", "text/x-ruby", "Ruby program", "files/code", "code"},
    {"php", "text/x-php", "PHP program", "files/code", "code"},
    {"pl pm", "text/x-perl", "Perl program", "files/code", "code"},
    {"lua", "text/x-lua", "Lua program", "files/code", "code"},
    {"sql", "text/x-sql", "SQL script", "files/code", "code"},
    {"cs", "text/x-csharp", "C# source code", "files/code", "code"},
    {"zig", "text/x-zig", "Zig source code", "files/code", "code"},
    {"hs", "text/x-haskell", "Haskell source code", "files/code", "code"},
    {"bat cmd ps1", "text/x-batch", "Windows script", "files/code", "code"},
    // Documents
    {"pdf", "application/pdf", "PDF document", "files/document", "other"},
    {"rtf", "application/rtf", "Rich text document", "files/document", "other"},
    {"doc docx odt", "application/x-word-processor", "Text processing document", "files/document", "other"},
    {"xls xlsx ods", "application/x-spreadsheet", "Spreadsheet", "files/document", "other"},
    {"ppt pptx odp", "application/x-presentation", "Presentation", "files/document", "other"},
    {"epub", "application/epub+zip", "Electronic book", "files/document", "other"},
    // Images
    {"png", "image/png", "PNG image", "files/image", "image"},
    {"jpg jpeg jpe", "image/jpeg", "JPEG image", "files/image", "image"},
    {"gif", "image/gif", "GIF image", "files/image", "image"},
    {"bmp dib", "image/bmp", "BMP image", "files/image", "image"},
    {"svg", "image/svg+xml", "SVG drawing", "files/image", "image"},
    {"webp", "image/webp", "WebP image", "files/image", "image"},
    {"tif tiff", "image/tiff", "TIFF image", "files/image", "image"},
    {"ico cur", "image/x-icon", "Icon", "files/image", "image"},
    {"ppm pgm pbm pnm", "image/x-portable-anymap", "Portable image", "files/image", "image"},
    {"tga", "image/x-tga", "TGA image", "files/image", "image"},
    {"qoi", "image/x-qoi", "QOI image", "files/image", "image"},
    {"heic heif avif", "image/heif", "HEIF image", "files/image", "image"},
    // Sound and video
    {"wav", "audio/x-wav", "WAV sound", "files/audio", "audio"},
    {"mp3", "audio/mpeg", "MP3 audio", "files/audio", "audio"},
    {"ogg oga opus", "audio/ogg", "Ogg audio", "files/audio", "audio"},
    {"flac", "audio/flac", "FLAC audio", "files/audio", "audio"},
    {"m4a aac", "audio/mp4", "AAC audio", "files/audio", "audio"},
    {"mid midi", "audio/midi", "MIDI music", "files/audio", "audio"},
    {"m3u m3u8 pls", "audio/x-playlist", "Playlist", "files/audio", "audio"},
    {"mp4 m4v", "video/mp4", "MP4 video", "files/video", "video"},
    {"mkv", "video/x-matroska", "Matroska video", "files/video", "video"},
    {"webm", "video/webm", "WebM video", "files/video", "video"},
    {"avi", "video/x-msvideo", "AVI video", "files/video", "video"},
    {"mov", "video/quicktime", "QuickTime video", "files/video", "video"},
    {"mpg mpeg", "video/mpeg", "MPEG video", "files/video", "video"},
    // Archives, disks, packages
    {"zip", "application/zip", "ZIP archive", "files/archive", "archive"},
    {"tar", "application/x-tar", "TAR archive", "files/archive", "archive"},
    {"gz tgz", "application/gzip", "Compressed archive (gzip)", "files/archive", "archive"},
    {"xz txz", "application/x-xz", "Compressed archive (xz)", "files/archive", "archive"},
    {"bz2 tbz", "application/x-bzip2", "Compressed archive (bzip2)", "files/archive", "archive"},
    {"zst", "application/zstd", "Compressed archive (zstd)", "files/archive", "archive"},
    {"7z", "application/x-7z-compressed", "7-Zip archive", "files/archive", "archive"},
    {"rar", "application/vnd.rar", "RAR archive", "files/archive", "archive"},
    {"a", "application/x-archive", "Program library", "files/archive", "archive"},
    {"mpk mpkg", "application/x-minipkg", "MiniOS package", "files/package", "package"},
    {"iso", "application/x-iso9660-image", "Disc image", "files/disk-image", "disk"},
    {"img raw", "application/x-disk-image", "Disk image", "files/disk-image", "disk"},
    {"qcow2 vdi vmdk vhd", "application/x-virtual-disk", "Virtual disk", "files/disk-image", "disk"},
    // Fonts and binary data
    {"ttf otf ttc", "font/ttf", "Font", "files/document", "other"},
    {"woff woff2", "font/woff", "Web font", "files/document", "other"},
    {"o", "application/x-object", "Object code", "files/executable", "other"},
    {"elf", "application/x-executable", "Program", "files/executable", "executable"},
    {"exe", "application/vnd.microsoft.portable-executable", "Windows program", "apps/winexe", "other"},
    {"dll msi", "application/x-msdownload", "Windows library or installer", "files/unknown", "other"},
    {"wasm", "application/wasm", "WebAssembly module", "files/executable", "other"},
    {"db sqlite sqlite3", "application/x-sqlite3", "Database", "files/unknown", "other"},
    {"bin dat", "application/octet-stream", "Binary data", "files/unknown", "other"},
    {"torrent", "application/x-bittorrent", "BitTorrent file", "files/unknown", "other"},
    {"crt pem cer", "application/x-x509-cert", "Certificate", "files/config", "text"},
    {"key pub", "application/x-key", "Key", "files/config", "text"},
};

// Well-known names without an extension.
const struct {
    const char *name, *extension;
} kNames[] = {
    {"makefile", "mk"}, {"gnumakefile", "mk"}, {"cmakelists.txt", "mk"}, {"readme", "txt"},
    {"license", "txt"}, {"copying", "txt"}, {"changelog", "txt"}, {"authors", "txt"},
    {".profile", "sh"}, {".shrc", "sh"}, {".bashrc", "sh"}, {".gitignore", "conf"},
};

const Known* byExtension(std::string_view extension)
{
    if (extension.empty()) return nullptr;
    for (const Known& type : kTypes)
        for (const char* p = type.extensions; *p;) {
            size_t n = std::strcspn(p, " ");
            if (extension == std::string_view(p, n)) return &type;
            p += n + (p[n] == ' ');
        }
    return nullptr;
}

FileType make(const char* mime, const char* description, const char* icon, const char* kind)
{
    return {mime, tr(description), icon, kind};
}
FileType make(const Known& k) { return make(k.mime, k.description, k.icon, k.kind); }

bool isText(std::string_view data, bool complete)
{
    // The sample may end in the middle of a character.
    if (!complete)
        for (int i = 0; i < 4 && !data.empty() && !utf8Valid(data); i++) data.remove_suffix(1);
    for (char c : data) {
        auto u = static_cast<unsigned char>(c);
        if (u < 0x20 && !std::strchr("\t\n\r\f\x1b", c)) return false;
        if (u == 0) return false;               // strchr finds the terminator
    }
    return utf8Valid(data);
}

const Known* byContent(int fd, std::string_view head)
{
    auto at = [&](size_t offset, std::string_view magic) {
        return head.size() >= offset + magic.size() && head.substr(offset, magic.size()) == magic;
    };
    using std::string_view_literals::operator""sv;
    static const struct {
        size_t offset;
        std::string_view magic;
        const char* extension;
    } kMagic[] = {
        {0, "\x89PNG\r\n\x1a\n"sv, "png"}, {0, "\xFF\xD8\xFF"sv, "jpg"}, {0, "GIF87a"sv, "gif"},
        {0, "GIF89a"sv, "gif"}, {0, "qoif"sv, "qoi"}, {0, "II*\0"sv, "tif"}, {0, "MM\0*"sv, "tif"},
        {0, "\0\0\1\0"sv, "ico"}, {0, "PK\3\4"sv, "zip"}, {0, "PK\5\6"sv, "zip"},
        {0, "\x1F\x8B"sv, "gz"}, {0, "\xFD" "7zXZ\0"sv, "xz"}, {0, "BZh"sv, "bz2"},
        {0, "\x28\xB5\x2F\xFD"sv, "zst"}, {0, "7z\xBC\xAF\x27\x1C"sv, "7z"}, {0, "Rar!\x1A\7"sv, "rar"},
        {257, "ustar"sv, "tar"}, {0, "!<arch>\n"sv, "a"}, {0, "%PDF-"sv, "pdf"}, {0, "{\\rtf"sv, "rtf"},
        {0, "ID3"sv, "mp3"}, {0, "\xFF\xFB"sv, "mp3"}, {0, "\xFF\xF3"sv, "mp3"}, {0, "OggS"sv, "ogg"},
        {0, "fLaC"sv, "flac"}, {0, "MThd"sv, "mid"}, {4, "ftypM4A"sv, "m4a"}, {4, "ftypheic"sv, "heic"},
        {4, "ftypavif"sv, "avif"}, {4, "ftypqt"sv, "mov"}, {4, "ftyp"sv, "mp4"},
        {0, "\x1A\x45\xDF\xA3"sv, "mkv"}, {0, "\0\1\0\0\0"sv, "ttf"}, {0, "OTTO"sv, "otf"},
        {0, "wOFF"sv, "woff"}, {0, "wOF2"sv, "woff2"}, {0, "SQLite format 3\0"sv, "db"},
        {0, "\0asm"sv, "wasm"}, {0, "QFI\xFB"sv, "qcow2"}, {0, "MZ"sv, "exe"},
    };
    for (const auto& m : kMagic)
        if (at(m.offset, m.magic)) return byExtension(m.extension);
    if (at(0, "RIFF")) return byExtension(at(8, "WAVE") ? "wav" : at(8, "AVI ") ? "avi" : at(8, "WEBP") ? "webp" : "bin");
    // "BM" alone could begin any text: the header size must be plausible, too.
    if (at(0, "BM") && head.size() > 18 && head[14] >= 12 && !head[15] && !head[16] && !head[17]) return byExtension("bmp");
    if (head.size() > 3 && head[0] == 'P' && head[1] >= '1' && head[1] <= '6' && (head[2] == '\n' || head[2] == ' '))
        return byExtension("ppm");
    char iso[5];
    if (pread(fd, iso, sizeof(iso), 32769) == sizeof(iso) && !std::memcmp(iso, "CD001", 5)) return byExtension("iso");
    if (at(510, "\x55\xAA")) return byExtension("img");         // boot sector
    return nullptr;
}

const Known* textByContent(std::string_view head)
{
    std::string start = lower(trim(head.substr(0, 512)));
    if (startsWith(start, "<!doctype html") || startsWith(start, "<html")) return byExtension("html");
    if (contains(start, "<svg") && (start[0] == '<')) return byExtension("svg");
    if (startsWith(start, "<?xml")) return byExtension("xml");
    return byExtension("txt");
}

FileType scriptType(std::string_view head)
{
    std::string line(head.substr(2, std::min(head.find('\n'), size_t{200}) - 2));
    for (const char* language : {"python", "perl", "ruby", "lua", "node"})
        if (contains(line, language)) {
            std::string_view l = language;
            return make(*byExtension(l == "python" ? "py" : l == "perl" ? "pl" : l == "ruby" ? "rb" : l == "lua" ? "lua" : "js"));
        }
    return make(*byExtension("sh"));
}

FileType folderType(const std::string& path)
{
    if (endsWith(lower(path), ".miniapp"))
        return make("application/x-miniapp", "Application", "apps/generic-app", "app");
    const char* icon = "files/folder";
    std::string home = homeDir();
    const struct {
        std::string path;
        const char* icon;
    } places[] = {
        {home, "files/folder-home"}, {home + "/Desktop", "files/folder-desktop"},
        {home + "/Documents", "files/folder-documents"}, {home + "/Downloads", "files/folder-downloads"},
        {home + "/Pictures", "files/folder-pictures"}, {home + "/Music", "files/folder-music"},
        {home + "/Applications", "files/folder-apps"}, {rootPath("/Applications"), "files/folder-apps"},
        {rootPath("/System"), "files/folder-system"},
    };
    for (const auto& place : places)
        if (path == place.path) icon = place.icon;
    if (pathParent(path) == rootPath("/Volumes"))
        return make("inode/mount-point", "Disk", "files/disk-external", "disk");
    return make("inode/directory", "Folder", icon, "folder");
}

}  // namespace

FileType fileType(const std::string& given, bool sniff)
{
    std::string path = given;
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    struct stat st;
    bool known = stat(path.c_str(), &st) == 0;
    if (!known && lstat(path.c_str(), &st) == 0)
        return make("inode/symlink", "Broken link", "files/symlink", "other");
    if (known && S_ISDIR(st.st_mode)) return folderType(path);
    if (known && S_ISBLK(st.st_mode)) return make("inode/blockdevice", "Disk device", "files/disk", "disk");
    if (known && !S_ISREG(st.st_mode)) return make("inode/special", "Special file", "files/unknown", "other");

    std::string name = lower(pathName(path)), extension = pathExtension(name);
    for (const auto& n : kNames)
        if (name == n.name) extension = n.extension;
    if (const Known* type = byExtension(extension)) return make(*type);
    if (known && sniff && st.st_size == 0) return make("application/x-empty", "Empty file", "files/text", "text");

    detail::Fd fd(known && sniff ? open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1);
    char buffer[4096];
    ssize_t n = fd.valid() ? pread(fd.get(), buffer, sizeof(buffer), 0) : 0;
    std::string_view head(buffer, n > 0 ? static_cast<size_t>(n) : 0);
    bool executable = known && (st.st_mode & 0111);
    if (head.size() > 18 && startsWith(head, "\x7F" "ELF")) {
        // e_type: 1 = object file, 4 = core dump; both byte orders put it at 16.
        int type = head[16] | head[17];
        if (type == 1) return make(*byExtension("o"));
        return make("application/x-executable", "Program", "files/executable", "executable");
    }
    if (startsWith(head, "#!")) return scriptType(head);
    if (!head.empty()) {
        if (const Known* type = byContent(fd.get(), head)) return make(*type);
        if (isText(head, st.st_size <= static_cast<int64_t>(head.size()))) return make(*textByContent(head));
        return make("application/octet-stream", "Binary data", "files/unknown", "other");
    }
    if (executable) return make("application/x-executable", "Program", "files/executable", "executable");
    return make("application/octet-stream", "Document", "files/unknown", "other");
}

std::string iconPath(const std::string& name)
{
    std::string directory = rootPath("/System/Library/Icons/");
    if (name.empty() || name[0] == '/' || contains("/" + name + "/", "/../"))
        return directory + "files/unknown.svg";
    return directory + name + ".svg";
}

}  // namespace base
