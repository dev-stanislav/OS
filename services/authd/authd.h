// The authorisation service.  docs/AUTHD.md describes the protocol.
//
//   server.cpp    socket, one thread per connection
//   handler.cpp   checks of messages, rights and passwords
//   accounts.cpp  the user database
//   settings.cpp  time, names, network, preferences, services, packages, power
//   volumes.cpp   mounting, formatting, checking
//   platform.cpp  everything that asks the kernel (replaced in tests)
#pragma once

#include <base/json.h>
#include <base/system.h>

#include <pthread.h>
#include <sys/types.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <minios.h>
#include <minios/socket.h>

// Marks texts for the catalogue; base::AdminConnection translates answers.
#define TEXT(text) text

namespace authd {

using base::Json;
using Progress = std::function<void(const Json&)>;

constexpr size_t kMaxMessage = 32 << 10;
constexpr uint64_t kAuthorizedMs = 5 * 60 * 1000;

// What only the kernel can do or tell.  errno on failure.
class Platform {
public:
    virtual ~Platform() {}
    virtual uint64_t now() = 0;                                 // monotonic, ms
    virtual bool setTime(int64_t unixSeconds) = 0;
    virtual bool setHostname(const std::string& name) = 0;
    virtual bool timezoneExists(const std::string& name) = 0;
    // A request to init (services/init/control.c): "reboot", "restart networkd"...
    // Its answer: "ok", "error TEXT", or "" when it cannot be reached.
    virtual std::string init(const std::string& request) = 0;
    virtual bool mount(const std::string& device, const std::string& target, const char* type,
                       uint32_t flags, const std::string& options) = 0;
    virtual bool unmount(const std::string& target) = 0;
    virtual std::vector<struct si_proc> processes() = 0;
    virtual std::vector<struct si_netif> interfaces() = 0;
    virtual std::vector<struct si_blockdev> devices() = 0;
    virtual std::vector<struct si_mount> mounts() = 0;
    // argv[0] is a path below /System/Commands.
    virtual base::CommandResult run(const std::vector<std::string>& argv, const base::CommandOptions& options) = 0;
};
Platform* systemPlatform();

struct Lock {
    explicit Lock(pthread_mutex_t* m) : mutex(m) { pthread_mutex_lock(m); }
    ~Lock() { pthread_mutex_unlock(mutex); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    pthread_mutex_t* mutex;
};

// --- Answers -------------------------------------------------------------------
Json success();
// `text` is a TEXT(); `detail` is for the log and curious people.
Json refusal(const char* code, const char* text, const std::string& detail = "");
Json failed(const char* text, const std::string& detail = "");

// --- User database -----------------------------------------------------------------
struct Account {
    std::string name, fullName, home, shell;
    std::string hash;           // from shadow; "*" when there is none
    uid_t uid = 0;
    gid_t gid = 0;
};
bool findAccount(const std::string& name, Account* out);
bool findAccount(uid_t uid, Account* out);
bool isAdministrator(const std::string& name);                  // member of wheel
bool isPerson(const Account& a);                                // uid 1000 .. 59999
bool validUserName(const std::string& name);
// The functions below return nullptr or the TEXT() of the problem.
const char* checkNewPassword(const std::string& password);
const char* checkFullName(const std::string& name);
const char* addAccount(const std::string& name, const std::string& fullName, const std::string& password,
                       bool admin, uid_t* uid);
const char* removeAccount(const std::string& name, bool deleteHome);
const char* setPassword(const std::string& name, const std::string& password);
const char* setAdministrator(const std::string& name, bool admin);
const char* setFullName(const std::string& name, const std::string& fullName);

// --- Requests ------------------------------------------------------------------------
struct Caller {                 // one connection
    uid_t uid = 0;
    gid_t gid = 0;
    pid_t pid = 0;
    std::string name;           // "" when the uid is not in the database
    std::string authorizedAs;   // the administrator whose password was given
    uint64_t authorizedUntil = 0;
};

class Authority {
public:
    explicit Authority(Platform* platform) : platform_(platform) {}
    // Handles one message, which is overwritten because it may hold a password.
    Json handle(Caller& caller, std::string* message, const Progress& progress);

private:
    friend struct Operations;
    enum Check { Good, Bad, Throttled };
    // Every attempt counts as a failure until it has succeeded, so that parallel
    // attempts do not get around the delay.
    Check checkPassword(const Caller& caller, const std::string& user, const std::string& password, int* wait);
    Json passwordAnswer(Check check, int wait);
    bool authorized(const Caller& caller);

    Json verify(Caller& caller, const Json& m);
    Json authorize(Caller& caller, const Json& m);
    Json status(Caller& caller);
    Json userPassword(Caller& caller, const Json& m);
    Json userRemove(Caller& caller, const Json& m);
    Json userFullName(Caller& caller, const Json& m);

    Json power(const Json& m);
    Json timeSet(const Json& m);
    Json timezoneSet(const Json& m);
    Json hostnameSet(const Json& m);
    Json networkSet(const Json& m);
    Json prefsSet(const Json& m);
    Json service(const Json& m);
    Json package(const Json& m, const Progress& progress);

    bool findDevice(const std::string& name, struct si_blockdev* out, Json* problem);
    bool volumeFree(const struct si_blockdev& device, Json* problem);
    Json mountVolume(Caller& caller, const Json& m);
    Json unmountVolume(Caller& caller, const Json& m);
    Json formatVolume(const Json& m, const Progress& progress);
    Json checkVolume(const Json& m, const Progress& progress);

    struct Attempts {
        unsigned failures = 0;
        uint64_t last = 0, blockedUntil = 0;
    };
    Platform* platform_;
    pthread_mutex_t attemptsMutex_ = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_t packagesMutex_ = PTHREAD_MUTEX_INITIALIZER;     // one installation at a time
    pthread_mutex_t volumesMutex_ = PTHREAD_MUTEX_INITIALIZER;
    std::map<std::string, Attempts> attempts_;
};

// Listens at `path` and serves until `stop` becomes readable.  false + errno
// when the socket cannot be created.
bool serve(Authority& authority, const std::string& path, int stop);

}  // namespace authd
