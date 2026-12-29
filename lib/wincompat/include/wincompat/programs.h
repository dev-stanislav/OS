#pragma once
#include <base/files.h>
#include <base/strings.h>
#include <wincompat/runtime.h>
#include <wincompat/install.h>

namespace wincompat
{
constexpr const char* examplesFolder = "/Library/Windows";
inline string importsFolder() { return base::pathJoin(base::userDir("Downloads"), "Windows"); }

inline vector<string> programs(const string& folder, bool archives = false)
{
    vector<base::DirEntry> entries;
    vector<string> files;
    if (base::listDir(folder, &entries)) {
        for (const auto& entry : entries) {
            if (entry.link || !S_ISREG(entry.st.st_mode)) continue;
            auto ext = base::pathExtension(entry.name);
            if (ext != "exe" && !(archives && ext == "zip")) continue;
            files.push_back(entry.path(folder));
        }
    }
    return files;
}

inline string resolve(const string& name)
{
    if (base::exists(name) || name.find('/') != string::npos) return name;
    auto key = base::lower(name);
    for (const string& dir : {importsFolder(), string(examplesFolder)})
        for (const string& file : programs(dir, true))
            if (base::lower(base::pathName(file)) == key) return file;
    for (const string& file : installedPrograms())
        if (base::lower(base::pathName(file)) == key) return file;
    return name;
}

inline bool readProgram(const string& path, string& data, string& error)
{
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        error = "Not a regular file: " + path;
        return false;
    }
    if (st.st_size > (32 << 20)) {
        error = "EXE exceeds the 32 MiB file limit";
        return false;
    }
    if (!base::readFile(path, &data, 32 << 20)) {
        error = "Cannot read " + path;
        return false;
    }
    return true;
}
}
