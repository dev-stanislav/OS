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
// Validates the manifest; the reason for a refusal is in *error.  Whether the
// program exists shows when it is started.
bool loadApp(const std::string& bundle, AppInfo* out, std::string* error = nullptr);
// /Applications, then ~/Applications (which cannot replace a system app); sorted
// by name.  Includes hidden ones.
std::vector<AppInfo> installedApps();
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
std::vector<AppInfo> appsForType(const std::string& mime, const std::string& extension = "");
// A type, or "x-scheme-handler/https" for links.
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
// Starts the program itself, for the desktop shell: a session of its own, output
// to ~/Library/Logs/<id>.log, LUMA_TOKEN and LUMA_CAPTURE_TOKEN as described in
// <luma/session.h>.  `environment` holds additional "NAME=value" strings.  The
// caller must wait for the process.  Programs with "terminal": true are opened
// in the Terminal, which gets the arguments "--run", program, files...
LaunchResult startApp(const AppInfo& app, const std::vector<std::string>& files = {},
                      const std::vector<std::string>& environment = {});
// Hands files to a running instance and activates it; false = there is none.
bool openInRunningApp(const std::string& id, const std::vector<std::string>& files);
// Opens documents, folders, URLs and application bundles like a double click.
LaunchResult openPath(const std::string& path);
void addRecent(const std::string& path);
std::vector<std::string> recentFiles();                 // newest first, existing only

}  // namespace base
