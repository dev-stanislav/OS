// Child processes, privileged requests, translations, logging.
#pragma once

#include <sys/types.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <base/json.h>

namespace base {

// "You do not have permission": an errno value for people, translated.
std::string errorText(int error);

// --- Child processes ---------------------------------------------------------
struct CommandResult {
    int status = -1;            // exit code, 128 + signal, -1 = could not start
    std::string output;         // stdout (and stderr unless split; also the
                                // reason when the program could not start)
    std::string errors;
};
struct CommandOptions {
    std::string input, directory;
    bool splitErrors = false;
    int timeoutMs = 0;          // 0 = none; the process is killed afterwards
    size_t outputLimit = 4 << 20;
    std::function<void(const std::string& chunk)> onOutput;     // as it arrives
};
// argv[0] without a slash is searched in $PATH.  The program gets a process
// group of its own; the environment is inherited.
CommandResult runCommand(const std::vector<std::string>& argv, const CommandOptions& options = {});

// --- Authorisation service (services/authd) ------------------------------------
// Administrative operations run in authd, which checks the caller's uid and
// asks for the password of an administrator.  Requests and answers are JSON:
//   {"op": "verify", "user": "ann", "password": "..."}
//   {"op": "authorize", "password": "..."}   unlocks this connection, 5 minutes
//   {"op": "power", "action": "restart" | "off"}
//   {"op": "time_set", "unix": n}  {"op": "timezone_set", "zone": "Europe/Kyiv"}
//   {"op": "hostname_set", "name": s}
//   {"op": "network_set", "interface": s, "mode": "dhcp" | "static", ...}
//   {"op": "user_add", "name": s, "full_name": s, "password": s, "admin": b}
//   {"op": "user_remove", "name": s, "delete_home": b}
//   {"op": "user_password", "name": s, "old": s, "new": s}
//   {"op": "user_admin", "name": s, "admin": b}
//   {"op": "package_install", "path" | "id": s}  {"op": "package_remove", "id": s}
//   {"op": "update_apply", "path": s}  {"op": "service", "name": s, "action": s}
//   {"op": "mount" | "unmount" | "format" | "check", "device": s, ...}
//   {"op": "user_full_name", "name": s, "full_name": s}
//   {"op": "status"} -> "user", "admin", "authorized"  {"op": "deauthorize"}
//   {"op": "prefs_set", "domain": s, "key": s, "value": s}     machine-wide
// Answer: {"ok": true, ...} or {"ok": false, "error": text,
//          "code": "auth_required" | "denied" | "failed" | "throttled"}
// "error" is translated already.  All fields and rules: docs/AUTHD.md.
#define AUTHD_SOCKET "/Temporary/run/auth.sock"
class AdminConnection {
public:
    AdminConnection();
    ~AdminConnection();
    bool connected() const { return fd_ >= 0; }
    // Blocks (use a worker thread for slow operations).  Always returns an
    // answer with "ok"; messages without it go to onProgress.  After a timeout
    // the connection is closed.
    Json request(const Json& message, int timeoutMs = 30000,
                 const std::function<void(const Json&)>& onProgress = {});
private:
    int fd_ = -1;
};

struct UserInfo {
    std::string name, fullName, home, shell;
    uid_t uid = 0;
    gid_t gid = 0;
    bool admin = false;         // member of "wheel"
};
std::vector<UserInfo> systemUsers();                    // people (uid >= 1000)
UserInfo currentUser();

// --- Translations ------------------------------------------------------------------
// The English text is the key.  Catalogues are text files with lines
//     English text = Український текст
// ("\n" and "\=" are escapes): /System/Library/Locales/uk/*.lang and
// <bundle>/uk.lang.  Unknown texts are returned unchanged.
const char* tr(const char* text);
// Plural forms, separated by '|': "%d file|%d files" -> "%d файл|%d файли|%d файлів".
std::string trn(const char* forms, int64_t n);
// Adds an application's catalogue.  A file named after another language than the
// current one ("uk.lang") is remembered, but has no effect.
void loadTranslations(const std::string& file);
std::string language();                                 // "en", "uk"
// Overrides the setting of the "locale" domain for this process.
void setLanguage(const std::string& code);

std::string formatTime(int64_t unixSeconds, bool seconds = false);      // locale settings
std::string formatDate(int64_t unixSeconds, bool withYear = true);      // "21 December 2026"
std::string formatDateShort(int64_t unixSeconds);       // "Today 14:05", "21 Dec 2026"
// Standalone names are capitalised ("Грудень"), others fit after a day ("грудня").
std::string monthName(int month /* 0..11 */, bool standalone = true);
std::string weekdayName(int day /* 0 = Sunday */, bool shortForm = false);

// --- Notifications ---------------------------------------------------------------------
// Sent to the desktop shell: SOCK_SEQPACKET, one JSON object per packet, at
// /Temporary/run/shell-<uid>.sock.
//   {"type": "notify", "app": id, "id": s, "title": s, "body": s, "icon": name,
//    "actions": [{"id": "open", "title": "Open"}], "sound": true, "urgent": false}
// The shell answers on the same connection when the user reacts:
//   {"type": "activated", "id": s, "action": "" | "open"}
struct Notification {
    std::string id, title, body, icon;
    std::vector<std::pair<std::string, std::string>> actions;   // id, title
    bool sound = false, urgent = false;
};
// Never blocks; false when no shell took it.
bool postNotification(const std::string& appId, const Notification& n);
// Reactions: a descriptor to poll (-1 before the first notification or when the
// shell has gone), and the next reaction that has arrived.
int notificationFd();
bool nextNotificationAction(std::string* id, std::string* action);

// --- Logging ---------------------------------------------------------------------------
// To stderr as "name: text"; init stores the output of services and the shell
// that of applications in ~/Library/Logs.
void logError(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void logInfo(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

uint64_t nowMs();                                       // monotonic

}  // namespace base

using base::tr;
