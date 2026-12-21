// uitree: shows the user interface of running applications as text.  For tests,
// for debugging and as a start for assistive programs; see lib/minikit/src/window/
// inspect.cpp for who may ask.
#include <base/files.h>
#include <base/json.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <signal.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

using base::Json;

namespace {

const char kUsage[] =
    "Usage: uitree [-j] [-r ROLE] [-t TEXT] [APPLICATION]\n"
    "Shows windows and their contents of running applications (name or process number).\n"
    "  -j       JSON, one line per application\n"
    "  -r ROLE  only elements of this kind (button, textfield, item, menuitem, ...)\n"
    "  -t TEXT  only elements which contain TEXT\n"
    "Every element is shown with its position on the screen: x,y width x height.\n";

struct Filter {
    std::string role, text;
    bool on() const { return !role.empty() || !text.empty(); }
    bool matches(const Json& e) const
    {
        if (!role.empty() && e["role"].asString() != role) return false;
        if (text.empty()) return true;
        for (const char* key : {"text", "name", "value"})
            if (e[key].asString().find(text) != std::string::npos) return true;
        return false;
    }
};

std::string oneLine(std::string s)
{
    for (char& c : s)
        if (c == '\n' || c == '\t' || c == '\r') c = ' ';
    if (s.size() <= 100) return s;
    size_t end = 100;
    while ((static_cast<unsigned char>(s[end]) & 0xc0) == 0x80) end--;
    return s.substr(0, end) + "...";
}

void show(const Json& e, int depth, const Filter& filter)
{
    bool match = !filter.on() || filter.matches(e);
    if (match) {
        const std::vector<Json>& r = e["rect"].items();
        std::string line(static_cast<size_t>(filter.on() ? 0 : depth) * 2, ' ');
        line += e["role"].asString();
        if (e.has("text")) line += " \"" + oneLine(e["text"].asString()) + "\"";
        if (e.has("name")) line += " (" + e["name"].asString() + ")";
        if (e.has("value")) line += " = " + oneLine(e["value"].asString());
        if (r.size() == 4)
            line += "  " + std::to_string(r[0].asInt()) + "," + std::to_string(r[1].asInt()) + " " +
                    std::to_string(r[2].asInt()) + "x" + std::to_string(r[3].asInt());
        for (const char* flag : {"selected", "focused", "hidden"})
            if (e[flag].asBool()) line += std::string(" ") + flag;
        if (!e["enabled"].asBool(true)) line += " disabled";
        puts(line.c_str());
    }
    for (const Json& child : e["views"].items()) show(child, depth + 1, filter);
}

// 1 = answered, 0 = refused or silent, -1 = the application has ended.
int ask(const std::string& path, std::string* out)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    if (fd < 0 || path.size() >= sizeof(address.sun_path)) return 0;
    memcpy(address.sun_path, path.c_str(), path.size() + 1);
    struct timeval limit = {5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    int result = 0;
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        result = errno == ECONNREFUSED || errno == ENOENT ? -1 : 0;
    } else {
        char part[16384];
        ssize_t n;
        while ((n = read(fd, part, sizeof(part))) > 0) out->append(part, static_cast<size_t>(n));
        result = n == 0 && !out->empty();
    }
    close(fd);
    return result;
}

}  // namespace

int main(int argc, char** argv)
{
    bool json = false;
    Filter filter;
    int option;
    while ((option = getopt(argc, argv, "jr:t:h")) != -1) {
        if (option == 'j') json = true;
        else if (option == 'r') filter.role = optarg;
        else if (option == 't') filter.text = optarg;
        else return fputs(kUsage, option == 'h' ? stdout : stderr), option == 'h' ? 0 : 2;
    }
    if (argc - optind > 1) return fputs(kUsage, stderr), 2;
    std::string wanted = optind < argc ? argv[optind] : "";

    std::string directory = base::rootPath("/Temporary/run");
    std::vector<base::DirEntry> entries;
    if (!base::listDir(directory, &entries)) return perror("uitree"), 1;
    int answers = 0, refused = 0;
    for (const base::DirEntry& entry : entries) {
        if (entry.name.rfind("ui-", 0) != 0 || entry.name.size() < 8) continue;
        std::string path = directory + "/" + entry.name, text;
        int pid = atoi(entry.name.c_str() + 3);
        int state = ask(path, &text);
        if (state < 0 && kill(pid, 0) != 0 && errno == ESRCH) unlink(path.c_str());     // left by a crash
        if (state <= 0) {
            refused += state == 0;
            continue;
        }
        Json app;
        std::string error;
        if (!Json::parse(text, &app, &error)) {
            fprintf(stderr, "uitree: process %d: %s\n", pid, error.c_str());
            continue;
        }
        if (!wanted.empty() && app["app"].asString() != wanted && std::to_string(pid) != wanted) continue;
        answers++;
        if (json) {
            puts(text.c_str());
            continue;
        }
        if (!filter.on()) printf("%s (process %d)\n", app["app"].asString().c_str(), pid);
        for (const Json& window : app["windows"].items()) {
            const std::vector<Json>& r = window["rect"].items();
            if (!filter.on() && r.size() == 4)
                printf("  window \"%s\"  %d,%d %dx%d%s%s\n", oneLine(window["title"].asString()).c_str(),
                       static_cast<int>(r[0].asInt()), static_cast<int>(r[1].asInt()), static_cast<int>(r[2].asInt()),
                       static_cast<int>(r[3].asInt()), window["active"].asBool() ? " active" : "",
                       window["minimized"].asBool() ? " minimized" : "");
            for (const Json& view : window["views"].items()) show(view, 2, filter);
        }
    }
    if (answers) return 0;
    if (refused)
        fputs("uitree: the applications refused; ask as root, or allow it in the settings\n", stderr);
    else
        fprintf(stderr, "uitree: %s\n", wanted.empty() ? "no application with windows is running" : "no such application");
    return 1;
}
