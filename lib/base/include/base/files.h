// Paths, whole-file access, directory listings, recursive operations, trash.
#pragma once

#include <sys/stat.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace base {

// --- Paths (no file system access) ----------------------------------------
std::string pathJoin(std::string_view a, std::string_view b);
std::string pathParent(std::string_view path);          // "/a/b" -> "/a"
std::string pathName(std::string_view path);            // "/a/b.txt" -> "b.txt"
std::string pathStem(std::string_view path);            // -> "b"
std::string pathExtension(std::string_view path);       // -> "txt" (lower case)
std::string pathNormalize(std::string_view path);       // "." ".." "//"
std::string pathDisplay(std::string_view path);         // home directory as "~"

// System paths ("/System/Library/Fonts").  Unchanged on MiniOS; native tests put
// the directory named by the environment variable MINIOS_ROOT in front.
std::string rootPath(const std::string& path);
std::string homeDir();                                  // $HOME, else from the user database
// Desktop, Documents, Downloads, Pictures, Music, or "" for the home itself.
std::string userDir(const char* name);
// ~/Library/Application Support/<app>, created when missing.
std::string appDataDir(const char* app);

// --- Whole files -------------------------------------------------------------
bool exists(const std::string& path);
bool isDirectory(const std::string& path);
bool readFile(const std::string& path, std::string* out, size_t limit = 64 << 20);
// Writes a temporary file, syncs it and renames it over `path`, so the old or
// the new content survives a crash.  Keeps mode and owner.  errno on failure.
bool writeFile(const std::string& path, std::string_view data, int mode = 0644);
bool makeDirs(const std::string& path, int mode = 0755);

struct DirEntry {
    std::string name;
    struct stat st;             // lstat; for links to directories see `directory`
    bool link = false;
    bool directory = false;     // following links
    std::string path(const std::string& parent) const { return pathJoin(parent, name); }
};
// Sorted by naturalCompare, directories first when asked.  false + errno.
bool listDir(const std::string& path, std::vector<DirEntry>* out, bool hidden = false,
             bool directoriesFirst = true);

// --- Recursive operations with progress (call from a worker thread) ------------
struct Progress {
    uint64_t bytesDone = 0, bytesTotal = 0;
    uint64_t filesDone = 0, filesTotal = 0;
    std::string current;
};
// Replace swaps the whole item (folders are not merged), and only after the new
// one is complete.
enum class Conflict { Replace, Skip, KeepBoth, Cancel };
struct FileOperation {
    std::function<bool(const Progress&)> onProgress;            // false = cancel
    std::function<Conflict(const std::string& existing)> onConflict;    // default KeepBoth
    std::string error;                                          // first failure, readable
    bool cancelled = false;     // cancellation can leave error empty
    // Called only for committed top-level transfers, with the actual destination
    // name (including any suffix chosen by KeepBoth). No callback for skips.
    std::function<void(const std::string&, const std::string&)> onCommitted;
    // Mode, times and (for root) owner are kept, symbolic links stay links.  Items
    // appear under their name when they are complete; an item that fails leaves
    // nothing behind and does not stop the others, unless the disk is full.
    bool copy(const std::vector<std::string>& sources, const std::string& directory);
    bool move(const std::vector<std::string>& sources, const std::string& directory);
    bool remove(const std::vector<std::string>& paths);         // permanent
};
uint64_t treeSize(const std::string& path, const std::function<bool()>& cancelled = {});
// "Report.txt" -> "Report 2.txt" when taken.
std::string uniqueName(const std::string& directory, const std::string& name);

// --- Trash: ~/.Trash with ~/.Trash/.index.json remembering origins ----------------
// On success each moved item's chosen name inside the trash is appended to moved.
bool moveToTrash(const std::vector<std::string>& paths, std::string* error,
                 std::vector<std::string>* moved = nullptr);
struct TrashItem {
    std::string name;           // inside ~/.Trash
    std::string original;       // full original path, "" when unknown
    int64_t deletedAt = 0;
};
std::vector<TrashItem> trashItems();                    // newest first
bool restoreFromTrash(const std::string& name, std::string* error);
bool emptyTrash(std::string* error);
std::string trashDir();

}  // namespace base
