// MiniPkg 2: signed packages, repositories, transactions.  docs/PACKAGES.md
// describes the formats.
//
// Paths go through base::rootPath().  Changes need write access to
// /Library/Packages (root); reading works for everyone.
#pragma once

#include <base/json.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace archive { class Reader; }

namespace pkg {

struct Request;

// --- Versions: semver.org, with "1" and "1.2" accepted as 1.0.0 and 1.2.0 ---------
struct Version {
    uint32_t major = 0, minor = 0, patch = 0;
    std::vector<std::string> prerelease;        // "beta", "2"
    static bool parse(std::string_view text, Version* out);
    std::string str() const;                    // build metadata is dropped
};
int compare(const Version& a, const Version& b);        // <0, 0, >0

// ">=1.2 <2", "^1.4", "~1.4.2", "1.2" (= 1.2.x), "=1.2.0", "*", "1.x || >=3".
// Pre-releases only match when the range names one of the same version.
class Range {
public:
    static bool parse(std::string_view text, Range* out);
    bool matches(const Version& v) const;
    const std::string& str() const { return text_; }
private:
    enum Op { Less, LessEqual, Greater, GreaterEqual, Equal };
    struct Comparator { Op op; Version version; };
    std::vector<std::vector<Comparator>> any_;          // one list has to match
    std::string text_ = "*";
};

// --- Packages ------------------------------------------------------------------
struct Dependency {
    std::string id;
    Range range;
};
struct PackageFile {
    std::string path;           // below Payload/ and the installation directory
    uint64_t size = 0;
    uint32_t mode = 0644;
    std::string sha256;         // 64 lower-case hex digits
};
struct Command {
    std::string name, path;     // /Library/Commands/<name> -> <path> in the package
};
struct Manifest {
    std::string id, name, version, type, architecture, minimumSystem;
    std::string summary, description;           // translated when the package offers it
    std::string developer, licence, category, homepage;
    std::vector<Dependency> dependencies;
    std::vector<Command> commands;
    std::vector<PackageFile> files;             // empty in entries of a repository index
    uint64_t installedSize = 0;
    Version parsedVersion;
    base::Json json;                            // the original document
};
bool parseManifest(const base::Json& json, bool withFiles, Manifest* out, std::string* error);
bool validId(std::string_view id);
// "/Applications/<id>.miniapp" or "/Library/Packages/<id>" (without rootPath()).
std::string installPath(const Manifest& manifest);

enum class Trust { Trusted, Unsigned, UnknownKey, BadSignature };
const char* trustText(Trust trust);             // "signed", "unsigned", ...

struct Key {
    std::string id, name;
    uint8_t publicKey[65];
};
std::vector<Key> trustedKeys();                 // /System/Config/keys/*.json
// `signature` is the text of a signature.json.
Trust checkSignature(std::string_view data, const std::string& signature, Key* signer = nullptr);

struct Package {                                // an opened .mpk file
    std::string path;
    Manifest manifest;
    Trust trust = Trust::Unsigned;
    std::string keyName;
    std::shared_ptr<archive::Reader> reader;
};
// Checks structure and signature.  The contents of the files are verified when
// they are unpacked, or by verifyPackage().
bool openPackage(const std::string& path, Package* out, std::string* error);
bool verifyPackage(const Package& package, std::string* error);

// --- Repositories -----------------------------------------------------------------
struct Repository {
    std::string name, url;                      // http(s)://, file:// or a directory
    bool enabled = true;
};
struct Available {                              // one version in one repository
    Manifest manifest;
    std::string repository, file, sha256;
    uint64_t size = 0;                          // download
    std::string icon;                           // SVG text or ""
};
struct Installed {
    Manifest manifest;
    int64_t installedAt = 0;
    std::string source;                         // name of the repository or "file"
    std::string trust, keyName;                 // trustText()
    bool requested = true;                      // false: only a dependency
    std::string previousVersion;                // for rollback, "" = none
    std::string path;                           // with rootPath()
};

// --- Operations ---------------------------------------------------------------------
struct Event {
    const char* stage = "";     // "download" "verify" "unpack" "install" "remove"
    std::string id;
    uint64_t done = 0, total = 0;               // bytes; total 0 = unknown
};
struct Options {
    bool allowUnsigned = false;                 // only for local files
    bool allowDowngrade = false;
    bool dryRun = false;                        // only compute Change records
    bool refresh = false;                       // fetch indexes again first
    std::function<bool(const Event&)> onProgress;   // false = cancel (not once it commits)
};
struct Change {
    enum Kind { Install, Upgrade, Downgrade, Reinstall, Remove } kind = Install;
    std::string id, name, from, to;             // versions
    uint64_t download = 0, installedSize = 0;
    bool automatic = false;                     // pulled in as a dependency
    std::string trust;
};
const char* changeText(Change::Kind kind);      // "install", "upgrade", ...

class Manager {
public:
    Manager();
    bool canModify() const;

    // Installed packages, sorted by id.  Damaged records are reported by problems().
    std::vector<Installed> installed() const;
    bool find(const std::string& id, Installed* out) const;
    std::vector<std::string> requiredBy(const std::string& id) const;

    std::vector<Repository> repositories() const;
    bool setRepositories(const std::vector<Repository>& list, std::string* error);
    // Reads the indexes: local ones directly, others from the cache, which is
    // fetched again when force is set or it is older than six hours (root only).
    // Unusable repositories are skipped and described in warnings().
    bool load(bool force = false);
    const std::vector<std::string>& warnings() const { return warnings_; }
    // Newest suitable version of every package, sorted by name.
    std::vector<Available> available() const;
    std::vector<Available> search(const std::string& query) const;
    std::vector<Available> versions(const std::string& id) const;   // newest first
    bool newest(const std::string& id, Available* out) const;
    std::vector<Change> updates() const;

    // `what`: paths of .mpk files, "id", or "id@range".
    bool install(const std::vector<std::string>& what, const Options& options,
                 std::vector<Change>* changes, std::string* error);
    // Everything when `ids` is empty; then updates that do not fit are skipped with
    // a warning.
    bool upgrade(const std::vector<std::string>& ids, const Options& options,
                 std::vector<Change>* changes, std::string* error);
    bool remove(const std::vector<std::string>& ids, const Options& options,
                std::vector<Change>* changes, std::string* error);
    bool rollback(const std::string& id, const Options& options, std::vector<Change>* changes,
                  std::string* error);

    // Differences between the disk and the manifest; empty = intact.
    bool verify(const std::string& id, std::vector<std::string>* problems, std::string* error) const;
    // Completes or undoes an interrupted transaction.  `what` says what was done,
    // "" when there was nothing to do.
    bool recover(std::string* what, std::string* error);
    // Removes downloads and other leftovers; returns the number of freed bytes.
    uint64_t clean(std::string* error);

private:
    // Everything install() and upgrade() share once it is clear what is wanted.
    bool perform(std::vector<Package>& files, std::vector<Request>& requests, bool skipMisfits,
                 const Options& options, std::vector<Change>* changes, std::string* error);
    bool fetchIndex(const Repository& r, bool force, std::string* text, std::string* error);
    bool obtain(const Available& a, const Options& options, std::string* path, std::string* error);

    std::vector<Available> available_;          // every suitable version, newest first
    std::vector<std::string> warnings_;
    bool loaded_ = false;
};

// For errors about a package that needs another architecture or a newer system.
std::string systemArchitecture();
std::string systemVersion();

}  // namespace pkg
