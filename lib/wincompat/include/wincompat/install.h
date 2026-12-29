#pragma once
#include <wincompat/runtime.h>

namespace wincompat
{
// An installer only stages ordinary data. Publication in the account is
// explicit and separate from the Windows process and the archive reader.
class Package
{
public:
    // false without an error means "ordinary executable".
    bool archive(const string& path, string& error);
    bool installer(const string& path, const Runtime& runtime, string& error);
    bool install(string& directory, string& error) const;
    const string& name() const { return title; }
    const vector<string>& programs() const { return targets; }
    unsigned size() const { return total; }
    unsigned count() const { return unsigned(items.size()); }
private:
    string title;
    vector<File> items;
    vector<string> targets;
    unsigned total = 0;
    bool add(string name, string bytes, bool directory, string& error);
    bool finish(const string& path, string& error);
};

string installedFolder();
vector<string> installedPrograms();
string packageRoot(const string& program);
bool mountAssets(Runtime& runtime, const string& path, string& error);
bool uninstall(const string& program, string& error);
}
