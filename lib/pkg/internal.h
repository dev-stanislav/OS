// Shared by the parts of the package library.
#pragma once

#include <pkg/pkg.h>

#include <base/files.h>
#include <base/strings.h>

#include <sys/types.h>

namespace pkg {

constexpr const char* kRoot = "/Library/Packages";
constexpr const char* kDatabase = "/Library/Packages/db";
constexpr const char* kStaging = "/Library/Packages/.staging";
constexpr const char* kPrevious = "/Library/Packages/.previous";
constexpr const char* kCache = "/Library/Packages/.cache";
constexpr const char* kJournal = "/Library/Packages/.journal.json";
constexpr const char* kLock = "/Library/Packages/.lock";
constexpr const char* kRepositories = "/Library/Packages/repositories.json";
constexpr const char* kCommands = "/Library/Commands";
constexpr const char* kKeys = "/System/Config/keys";
// Used when repositories.json does not exist: packages that ship with the system.
constexpr const char* kSystemRepository = "/System/Library/Repository";
constexpr size_t kMaxManifest = 8u << 20;

inline bool set(std::string* error, const std::string& text)
{
    if (error) *error = text;
    return false;
}
bool lexists(const std::string& path);
std::string errnoText(const std::string& path);
bool removeTree(const std::string& path);       // never follows links; missing is fine
void syncDirectory(const std::string& path);
std::string fileHash(const std::string& path);  // "" when unreadable

bool loadRecord(const std::string& path, Installed* out, std::string* error);

// --- Transactions (transaction.cpp) ----------------------------------------------
//
// Everything is prepared in .staging/<id>/:
//   files/          the new files
//   slot/record.json, slot/files     becomes .previous/<id> (upgrades only)
//   incoming/       .previous/<id> during a rollback
// Writing the journal commits.  From then on every step looks at what exists, so
// that apply() can be repeated after a crash at any point.
struct Operation {
    enum Kind { Install, Remove, Rollback } kind = Install;
    std::string id, target;                     // target without rootPath()
    base::Json record;                          // new database record (not for Remove)
    base::Json oldRecord;                       // null when nothing was installed
    std::vector<Command> commands, oldCommands;
};
class Transaction {
public:
    bool lock(std::string* error);
    // Takes the lock, and recovers when the last transaction was interrupted.
    bool begin(std::string* error);
    ~Transaction();
    std::string staging(const std::string& id) const;
    std::vector<Operation> operations;
    // All or nothing, unless the machine stops; then recover() continues.
    bool commit(std::string* error);
    static bool recover(std::string* what, std::string* error);     // with the lock held

private:
    static bool apply(const Operation& op, std::string* error);
    static void undo(const Operation& op);
    static bool complete(const std::vector<Operation>& operations, std::string* error);
    static bool readJournal(std::vector<Operation>* out, std::string* error);
    int lock_ = -1;
    bool committed_ = false;
};

// Called before every change of a transaction; tests stop the process in it.
extern void (*stepHook)(const char* step);

}  // namespace pkg
