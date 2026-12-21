// json: format, check, query and change JSON documents.
#include <base/files.h>
#include <base/json.h>
#include <base/strings.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>

using base::Json;

static void usage(FILE* f)
{
    fputs("usage: json [-cklrnC] [-s value] [path] [file ...]\n"
          "\n"
          "Reads JSON from the files or standard input and prints it formatted.\n"
          "  path       .name  .list[0]  .list[-1]  .list[]  .\"name with spaces\"\n"
          "  -c         compact, one line per result\n"
          "  -r         strings without quotes\n"
          "  -k         names of an object, or indexes of a list\n"
          "  -l         length of an object, list or string\n"
          "  -s value   set the value at the path (JSON, or plain text) and print\n"
          "             the whole document\n"
          "  -n, -C     never or always use colours (default: on a terminal)\n"
          "Exit status: 0 found, 1 nothing at that path, 2 invalid input.\n", f);
}

struct Step {
    enum { Name, Index, Each } kind = Name;
    std::string name;
    int64_t index = 0;
};

static bool parsePath(const std::string& text, std::vector<Step>* out)
{
    size_t i = 0;
    if (text == ".") return true;
    while (i < text.size()) {
        Step step;
        if (text[i] == '.') {
            i++;
            if (i < text.size() && text[i] == '[') continue;
            if (i < text.size() && text[i] == '"') {
                for (i++; i < text.size() && text[i] != '"'; i++) {
                    if (text[i] == '\\' && i + 1 < text.size()) i++;
                    step.name += text[i];
                }
                if (i++ >= text.size()) return false;
            } else {
                size_t end = std::min(text.find_first_of(".[", i), text.size());
                step.name = text.substr(i, end - i);
                i = end;
                if (step.name.empty()) return false;
            }
        } else if (text[i] == '[') {
            size_t end = text.find(']', i);
            if (end == std::string::npos) return false;
            std::string inside = text.substr(i + 1, end - i - 1);
            i = end + 1;
            step.kind = inside.empty() ? Step::Each : Step::Index;
            if (!inside.empty() && !base::parseInt(inside, &step.index)) return false;
        } else {
            return false;
        }
        out->push_back(step);
    }
    return true;
}

static void find(const Json& j, const std::vector<Step>& path, size_t at, std::vector<const Json*>* out)
{
    if (at == path.size()) return out->push_back(&j);
    const Step& s = path[at];
    if (s.kind == Step::Name) {
        if (j.has(s.name)) find(j[s.name], path, at + 1, out);
    } else if (s.kind == Step::Index) {
        int64_t size = static_cast<int64_t>(j.items().size()), i = s.index < 0 ? s.index + size : s.index;
        if (i >= 0 && i < size) find(j.items()[static_cast<size_t>(i)], path, at + 1, out);
    } else {
        for (const Json& item : j.items()) find(item, path, at + 1, out);
        for (const auto& member : j.members()) find(member.second, path, at + 1, out);
    }
}

// A changed copy; missing members are created, missing list elements are not.
static bool change(const Json& j, const std::vector<Step>& path, size_t at, const Json& value, Json* out)
{
    if (at == path.size()) { *out = value; return true; }
    const Step& s = path[at];
    *out = j;
    if (s.kind == Step::Name) {
        if (!j.isObject() && !j.isNull()) return false;
        if (j.isNull()) *out = Json::object();
        Json child;
        if (!change(j[s.name], path, at + 1, value, &child)) return false;
        out->set(s.name, child);
        return true;
    }
    if (s.kind == Step::Each && j.isObject()) {
        for (const auto& [name, old] : j.members()) {
            Json child;
            if (!change(old, path, at + 1, value, &child)) return false;
            out->set(name, child);
        }
        return true;
    }
    if (!j.isArray()) return false;
    int64_t size = static_cast<int64_t>(j.items().size()), i = s.index < 0 ? s.index + size : s.index;
    if (s.kind == Step::Index && (i < 0 || i > size)) return false;
    if (s.kind == Step::Index && i == size) out->push(Json());      // one past the end appends
    for (size_t k = 0; k < out->items().size(); k++) {
        if (s.kind == Step::Index && k != static_cast<size_t>(i)) continue;
        Json child, old = out->items()[k];
        if (!change(old, path, at + 1, value, &child)) return false;
        out->items()[k] = child;
    }
    return true;
}

static bool colours;
static void paint(const char* code, const std::string& text)
{
    if (colours) printf("\033[%sm%s\033[0m", code, text.c_str());
    else fputs(text.c_str(), stdout);
}
static void print(const Json& j, bool compact, int depth)
{
    std::string indent = compact ? "" : "\n" + std::string(static_cast<size_t>(depth + 1) * 2, ' ');
    std::string closing = compact ? "" : "\n" + std::string(static_cast<size_t>(depth) * 2, ' ');
    if (j.isObject() && j.size()) {
        const char* before = "{";
        for (const auto& [name, value] : j.members()) {
            printf("%s%s", before, indent.c_str());
            paint("36", Json(name).dump());
            fputs(compact ? ":" : ": ", stdout);
            print(value, compact, depth + 1);
            before = ",";
        }
        printf("%s}", closing.c_str());
    } else if (j.isArray() && j.size()) {
        const char* before = "[";
        for (const Json& item : j.items()) {
            printf("%s%s", before, indent.c_str());
            print(item, compact, depth + 1);
            before = ",";
        }
        printf("%s]", closing.c_str());
    } else {
        paint(j.isString() ? "32" : j.type() == Json::Number ? "33" : "35", j.dump());
    }
}

int main(int argc, char** argv)
{
    bool compact = false, plain = false, keys = false, length = false;
    const char* value = nullptr;
    int c;
    colours = isatty(STDOUT_FILENO);
    while ((c = getopt(argc, argv, "crklns:Ch")) != -1) {
        switch (c) {
        case 'c': compact = true; break;
        case 'r': plain = true; break;
        case 'k': keys = true; break;
        case 'l': length = true; break;
        case 'n': colours = false; break;
        case 'C': colours = true; break;
        case 's': value = optarg; break;
        case 'h': usage(stdout); return 0;
        default: usage(stderr); return 2;
        }
    }
    std::vector<Step> path;
    // A path starts with a dot or bracket and is not the name of a file.
    if (optind < argc && strchr(".[", argv[optind][0]) && !base::exists(argv[optind])) {
        if (!parsePath(argv[optind], &path))
            return fprintf(stderr, "json: %s: not a valid path\n", argv[optind]), 2;
        optind++;
    } else if (optind < argc && !strcmp(argv[optind], ".")) {
        optind++;
    }
    Json replacement;
    if (value && !Json::parse(value, &replacement)) replacement = Json(value);

    size_t found = 0;
    int status = 0;
    for (int i = optind; i < argc || i == optind; i++) {
        std::string text, error, name = i < argc ? argv[i] : "standard input";
        if (i < argc && name != "-") {
            if (!base::readFile(name, &text)) {
                fprintf(stderr, "json: %s: %s\n", name.c_str(), strerror(errno));
                status = 2;
                continue;
            }
        } else {
            char buf[4096];
            for (size_t n; (n = fread(buf, 1, sizeof(buf), stdin));) text.append(buf, n);
        }
        Json document, changed;
        if (!Json::parse(text, &document, &error)) {
            fprintf(stderr, "json: %s: %s\n", name.c_str(), error.c_str());
            status = 2;
            continue;
        }
        std::vector<const Json*> results;
        if (value) {
            if (change(document, path, 0, replacement, &changed)) results.push_back(&changed);
        } else {
            find(document, path, 0, &results);
        }
        for (const Json* j : results) {
            found++;
            if (keys) {
                for (const auto& member : j->members()) puts(member.first.c_str());
                for (size_t k = 0; k < j->items().size(); k++) printf("%zu\n", k);
            } else if (length) {
                printf("%zu\n", j->isString() ? base::utf8Length(j->asString()) : j->size());
            } else if (plain && j->isString()) {
                puts(j->asString().c_str());
            } else {
                print(*j, compact, 0);
                putchar('\n');
            }
        }
    }
    return status ? status : !found;
}
