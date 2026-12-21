// Application bundles, file types and starting programs.
//
// /Applications/<id>.miniapp/app.json (and ~/Applications):
//   { "id": "editor", "name": "Text Editor", "names": {"uk": "Редактор"},
//     "version": "1.0.0", "developer": "MiniOS", "category": "productivity",
//     "description": "...", "descriptions": {"uk": "..."},
//     "icon": "apps/editor",                system icon, or a file in the bundle
//     "executable": "editor",               default: the id
//     "documents": ["text/plain", "ext:md"],     types it can open
//     "keywords": ["text"], "capabilities": ["network", "capture"],
//     "terminal": false, "hidden": false, "singleInstance": true }
// categories: productivity utilities system media internet development games
#pragma once

#include <sys/types.h>

#include <string>
#include <vector>

namespace base {

struct AppInfo {
    std::string id, name, version, developer, category, description;
    std::string bundle;                 // directory
    std::string executable;             // full path
    std::string icon;                   // full path of the SVG
    std::vector<std::string> documents, keywords, capabilities;
    bool terminal = false, hidden = false, singleInstance = true;
    bool system = false;                // owned by root in /Applications
};
// Validates the manifest; the reason for a refusal is in *error.
bool loadApp(const std::string& bundle, AppInfo* out, std::string* error = nullptr);
std::vector<AppInfo> installedApps();                   // sorted by name
bool findApp(const std::string& id, AppInfo* out);

struct FileType {
    std::string mime;                   // "text/plain", "inode/directory"
    std::string description;            // translated, "Plain text document"
    std::string icon;                   // system icon name: "files/text"
    std::string kind;                   // text code image audio video archive
                                        // folder app package executable disk other
};
// By extension, then by content (first bytes) when `sniff`.
FileType fileType(const std::string& path, bool sniff = true);
std::string iconPath(const std::string& name);          // "symbols/search" -> SVG file

std::vector<AppInfo> appsForFile(const std::string& path);      // default app first
bool setDefaultApp(const std::string& mime, const std::string& appId);

// Starting programs, detached from the caller.
struct LaunchResult {
    bool ok = false;
    pid_t pid = 0;                      // 0 when a running instance was used
    std::string error;
};
// A running instance of a single-instance application receives the files instead
// (through the window server).  Otherwise the desktop shell starts the program
// ("launch", <luma/session.h>), so that it can show progress and notice crashes;
// without a shell (tests, recovery) it is started directly.
LaunchResult launchApp(const std::string& id, const std::vector<std::string>& files = {});
// Opens documents, folders, URLs and application bundles like a double click.
LaunchResult openPath(const std::string& path);
void addRecent(const std::string& path);
std::vector<std::string> recentFiles();                 // newest first, existing only

}  // namespace base
