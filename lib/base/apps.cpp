// Application bundles and which of them opens what.
#include <base/apps.h>
#include <base/files.h>
#include <base/json.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <base/system.h>

#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "internal.h"

namespace base {
namespace {

const char* const kCategories[] = {"productivity", "utilities", "system", "media",
                                   "internet", "development", "games"};

bool validId(std::string_view id)
{
    if (id.empty() || id.size() > 63 || id[0] == '.' || id[0] == '-') return false;     // luma_hello.app_id
    for (char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) return false;
    return true;
}
// A path inside the bundle.
bool validInner(const std::string& path)
{
    return !path.empty() && path[0] != '/' && !contains("/" + path + "/", "/../") &&
           path.find('\0') == std::string::npos;
}
bool validText(const std::string& text, size_t limit)
{
    if (text.size() > limit) return false;
    for (char c : text)
        if (static_cast<unsigned char>(c) < 0x20) return false;
    return true;
}

// "names": {"uk": ...} beats "name" in that language.
std::string localized(const Json& manifest, const char* key, const char* translations)
{
    const Json& text = manifest[translations][language()];
    return text.isString() && !text.asString().empty() ? text.asString() : manifest[key].asString();
}

bool strings(const Json& manifest, const char* key, std::vector<std::string>* out, std::string* error)
{
    const Json& list = manifest[key];
    if (list.isNull()) return true;
    *out = list.strings();
    bool ok = list.isArray() && out->size() == list.size() && out->size() <= 200;
    for (const std::string& s : *out) ok = ok && validText(s, 200);
    if (!ok) *error = format("\"%s\" must be a list of texts", key);
    return ok;
}

void scanFolder(const std::string& directory, std::vector<AppInfo>* apps)
{
    std::vector<DirEntry> entries;
    if (!listDir(directory, &entries)) return;
    for (const DirEntry& e : entries) {
        if (!e.directory || !endsWith(e.name, ".miniapp")) continue;
        AppInfo app;
        std::string error;
        if (!loadApp(e.path(directory), &app, &error)) {
            logError("%s: %s", e.path(directory).c_str(), error.c_str());
            continue;
        }
        // The first one wins: a copy at home cannot pose as a system application.
        auto same = [&](const AppInfo& a) { return a.id == app.id; };
        if (std::none_of(apps->begin(), apps->end(), same)) apps->push_back(std::move(app));
    }
}

// How well an application fits: 3 this extension, 2 this type, 1 a group such
// as "image/*", 0 not at all.
int fitness(const AppInfo& app, const std::string& mime, const std::string& extension)
{
    int best = 0;
    for (const std::string& pattern : app.documents) {
        if (startsWith(pattern, "ext:")) {
            if (!extension.empty() && lower(std::string_view(pattern).substr(4)) == extension) return 3;
        } else if (pattern == mime) {
            best = 2;
        } else if (pattern.size() > 2 && endsWith(pattern, "/*") &&
                   startsWith(mime, std::string_view(pattern).substr(0, pattern.size() - 1))) {
            best = std::max(best, 1);
        }
    }
    return best;
}

}  // namespace

bool loadApp(const std::string& bundle, AppInfo* out, std::string* error)
{
    std::string text, ignored;
    std::string& why = error ? *error : ignored;
    Json m;
    if (!readFile(bundle + "/app.json", &text, 256 << 10)) {
        why = format("app.json: %s", errorText(errno).c_str());
        return false;
    }
    if (!Json::parse(text, &m, &why)) return why = "app.json: " + why, false;
    auto refuse = [&](const std::string& reason) { return why = reason, false; };
    if (!m.isObject()) return refuse("app.json is not an object");

    AppInfo app;
    app.bundle = bundle;
    while (app.bundle.size() > 1 && app.bundle.back() == '/') app.bundle.pop_back();
    app.id = m["id"].asString();
    if (!validId(app.id)) return refuse("\"id\" may contain a-z, 0-9, '.', '-' and '_'");
    if (pathName(app.bundle) != app.id + ".miniapp") return refuse("the folder is not named after the \"id\"");
    app.name = localized(m, "name", "names");
    app.description = localized(m, "description", "descriptions");
    app.version = m["version"].asString("1.0");
    app.developer = m["developer"].asString();
    app.category = m["category"].asString("utilities");
    if (app.name.empty() || !validText(app.name, 60)) return refuse("\"name\" is missing or not usable");
    if (!validText(app.version, 40) || !validText(app.developer, 100) || app.description.size() > 4000)
        return refuse("\"version\", \"developer\" or \"description\" is not usable");
    if (std::none_of(std::begin(kCategories), std::end(kCategories), [&](const char* c) { return app.category == c; }))
        return refuse(format("unknown \"category\" \"%s\"", app.category.c_str()));

    std::string executable = m["executable"].asString(app.id), icon = m["icon"].asString();
    if (!validInner(executable)) return refuse("\"executable\" must be a path inside the bundle");
    app.executable = app.bundle + "/" + executable;
    if (!icon.empty() && !validInner(icon)) return refuse("\"icon\" must be a name or a path inside the bundle");
    app.icon = icon.empty() ? "" : pathExtension(icon) == "svg" ? app.bundle + "/" + icon : iconPath(icon);
    if (!exists(app.icon)) app.icon = iconPath("apps/generic-app");

    if (!strings(m, "documents", &app.documents, &why) || !strings(m, "keywords", &app.keywords, &why) ||
        !strings(m, "capabilities", &app.capabilities, &why))
        return false;
    app.terminal = m["terminal"].asBool(false);
    app.hidden = m["hidden"].asBool(false);
    app.singleInstance = m["singleInstance"].asBool(true);

    // Everything on the way to the program must belong to root, or "system"
    // would vouch for something that a user put there.
    struct stat st;
    app.system = pathParent(app.bundle) == rootPath("/Applications");
    for (const std::string& path : {app.bundle, app.bundle + "/app.json", app.executable})
        app.system = app.system && lstat(path.c_str(), &st) == 0 && !S_ISLNK(st.st_mode) && st.st_uid == 0 &&
                     !(st.st_mode & 022);
    *out = std::move(app);
    return true;
}

std::vector<AppInfo> installedApps()
{
    std::vector<AppInfo> apps;
    scanFolder(rootPath("/Applications"), &apps);
    scanFolder(homeDir() + "/Applications", &apps);
    std::sort(apps.begin(), apps.end(),
              [](const AppInfo& a, const AppInfo& b) { return naturalCompare(a.name, b.name) < 0; });
    return apps;
}

bool findApp(const std::string& id, AppInfo* out)
{
    if (!validId(id)) return false;
    return loadApp(rootPath("/Applications/" + id + ".miniapp"), out) ||
           loadApp(homeDir() + "/Applications/" + id + ".miniapp", out);
}

std::vector<AppInfo> appsForType(const std::string& mime, const std::string& extension)
{
    std::vector<std::pair<int, AppInfo>> found;
    std::string chosen = Prefs("documents").get(mime.c_str());
    // Whoever opens plain text can show source code and settings as well.
    bool text = startsWith(mime, "text/") || mime == "application/json" || mime == "application/x-empty";
    for (AppInfo& app : installedApps()) {
        int score = fitness(app, mime, extension) * 2;
        if (!score && text && fitness(app, "text/plain", "") >= 2) score = 1;
        if (!score) continue;
        if (app.id == chosen) score = 100;
        found.emplace_back(score, std::move(app));
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        return a.second.system && !b.second.system;
    });
    std::vector<AppInfo> apps;
    for (auto& f : found) apps.push_back(std::move(f.second));
    return apps;
}

std::vector<AppInfo> appsForFile(const std::string& path)
{
    return appsForType(fileType(path).mime, isDirectory(path) ? "" : pathExtension(path));
}

bool setDefaultApp(const std::string& mime, const std::string& appId)
{
    AppInfo app;
    return findApp(appId, &app) && Prefs("documents").set(mime.c_str(), appId);
}

void addRecent(const std::string& path)
{
    if (!startsWith(path, "/")) return;
    Prefs("recent").update("files", [&](std::string* value) {
        std::vector<std::string> files = Prefs::parseList(*value);
        files.erase(std::remove(files.begin(), files.end(), path), files.end());
        files.insert(files.begin(), path);
        if (files.size() > 50) files.resize(50);
        *value = Prefs::formatList(files);
        return true;
    });
}

std::vector<std::string> recentFiles()
{
    std::vector<std::string> files = Prefs("recent").getList("files");
    files.erase(std::remove_if(files.begin(), files.end(), [](const std::string& f) { return !exists(f); }), files.end());
    return files;
}

}  // namespace base
