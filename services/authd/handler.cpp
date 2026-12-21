// Checks messages, rights and passwords, then passes requests on.
#include "authd.h"

#include <base/files.h>
#include <base/strings.h>

#include <crypt.h>

#include <algorithm>

namespace authd {

using base::format;

Json success()
{
    Json answer = Json::object();
    answer.set("ok", true);
    return answer;
}
Json refusal(const char* code, const char* text, const std::string& detail)
{
    Json answer = Json::object();
    answer.set("ok", false);
    answer.set("error", text);
    answer.set("code", code);
    if (!detail.empty()) answer.set("detail", detail);
    return answer;
}
Json failed(const char* text, const std::string& detail) { return refusal("failed", text, detail); }

static Json result(const char* problem) { return problem ? failed(problem) : success(); }

// --- What messages may contain ----------------------------------------------------
enum Type { Text, Secret, Flag, Number };
struct Field {
    const char* name;
    Type type;
    bool optional;
};
struct Operation {
    const char* name;
    bool administrator;         // needs an authorised connection
    Field fields[8];            // ends with an empty name; anything else is refused
    Json (*run)(Authority&, Caller&, const Json&, const Progress&);
};

#define RUN(expression) \
    [](Authority& a, Caller& c, const Json& m, const Progress& p) -> Json { \
        (void)a, (void)c, (void)m, (void)p; \
        return expression; \
    }

struct Operations {
    static const Operation* find(const std::string& name);
};

const Operation* Operations::find(const std::string& name)
{
    static const Operation table[] = {
        {"verify", false, {{"user", Text, false}, {"password", Secret, false}}, RUN(a.verify(c, m))},
        {"authorize", false, {{"password", Secret, true}, {"user", Text, true}}, RUN(a.authorize(c, m))},
        {"deauthorize", false, {}, RUN((c.authorizedUntil = 0, success()))},
        {"status", false, {}, RUN(a.status(c))},
        {"power", false, {{"action", Text, false}}, RUN(a.power(m))},
        {"time_set", true, {{"unix", Number, false}}, RUN(a.timeSet(m))},
        {"timezone_set", true, {{"zone", Text, false}}, RUN(a.timezoneSet(m))},
        {"hostname_set", true, {{"name", Text, false}}, RUN(a.hostnameSet(m))},
        {"network_set", true, {{"interface", Text, false}, {"mode", Text, false}, {"address", Text, true},
                               {"netmask", Text, true}, {"gateway", Text, true}, {"dns", Text, true},
                               {"mtu", Number, true}}, RUN(a.networkSet(m))},
        {"prefs_set", true, {{"domain", Text, false}, {"key", Text, false}, {"value", Text, true}}, RUN(a.prefsSet(m))},
        {"user_add", true, {{"name", Text, false}, {"full_name", Text, false}, {"password", Secret, false},
                            {"admin", Flag, true}},
         [](Authority&, Caller&, const Json& m, const Progress&) -> Json {
             uid_t uid = 0;
             const char* problem = addAccount(m["name"].asString(), m["full_name"].asString(), m["password"].asString(),
                                              m["admin"].asBool(), &uid);
             if (problem) return failed(problem);
             Json answer = success();
             answer.set("uid", static_cast<int64_t>(uid));
             return answer;
         }},
        {"user_remove", true, {{"name", Text, false}, {"delete_home", Flag, true}}, RUN(a.userRemove(c, m))},
        {"user_password", false, {{"name", Text, false}, {"old", Secret, true}, {"new", Secret, false}},
         RUN(a.userPassword(c, m))},
        {"user_admin", true, {{"name", Text, false}, {"admin", Flag, false}},
         RUN(result(setAdministrator(m["name"].asString(), m["admin"].asBool())))},
        {"user_full_name", false, {{"name", Text, false}, {"full_name", Text, false}}, RUN(a.userFullName(c, m))},
        {"package_install", true, {{"path", Text, true}, {"id", Text, true}, {"allow_unsigned", Flag, true},
                                   {"allow_downgrade", Flag, true}}, RUN(a.package(m, p))},
        {"package_remove", true, {{"id", Text, false}}, RUN(a.package(m, p))},
        {"update_apply", true, {{"path", Text, true}}, RUN(a.package(m, p))},
        {"service", true, {{"name", Text, false}, {"action", Text, false}}, RUN(a.service(m))},
        {"mount", false, {{"device", Text, false}, {"name", Text, true}, {"type", Text, true}, {"readonly", Flag, true}},
         RUN(a.mountVolume(c, m))},
        {"unmount", false, {{"device", Text, false}}, RUN(a.unmountVolume(c, m))},
        {"format", true, {{"device", Text, false}, {"type", Text, false}, {"label", Text, true},
                          {"confirm", Text, false}, {"size", Number, false}}, RUN(a.formatVolume(m, p))},
        {"check", true, {{"device", Text, false}, {"repair", Flag, true}}, RUN(a.checkVolume(m, p))},
    };
    for (const Operation& o : table)
        if (name == o.name) return &o;
    return nullptr;
}

// nullptr, or why the message does not fit.  *fields gets a line for the log.
static const char* checkFields(const Operation& operation, const Json& message, std::string* fields)
{
    static const char malformed[] = TEXT("The request is malformed.");
    size_t expected = 1;                        // "op"
    for (const Field& f : operation.fields) {
        if (!f.name) break;
        const Json& value = message[f.name];
        if (!message.has(f.name)) {
            if (!f.optional) return malformed;
            continue;
        }
        expected++;
        switch (f.type) {
        case Flag:
            if (value.type() != Json::Bool) return malformed;
            fields->append(format(" %s=%s", f.name, value.asBool() ? "yes" : "no"));
            break;
        case Number: {
            double n = value.asNumber(-1);
            if (value.type() != Json::Number || n < 0 || n > 9007199254740992.0 || n != static_cast<double>(value.asInt()))
                return malformed;
            fields->append(format(" %s=%lld", f.name, static_cast<long long>(n)));
            break;
        }
        case Secret:
            if (!value.isString() || value.asString().size() > 1024 || value.asString().find('\0') != std::string::npos)
                return malformed;
            break;
        case Text:
            if (!value.isString() || value.asString().size() > 4096) return malformed;
            for (char c : value.asString())
                if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) return malformed;
            fields->append(format(" %s=%.200s", f.name, value.asString().c_str()));
        }
    }
    // Unknown and repeated members: somebody expects something that will not
    // happen, or tries to show different things to different readers.
    return expected == message.size() ? nullptr : malformed;
}

Json Authority::handle(Caller& caller, std::string* text, const Progress& progress)
{
    Json message, answer;
    std::string error, fields, name = "?";
    bool parsed = text->size() <= kMaxMessage && Json::parse(*text, &message, &error) && message.isObject();
    base::wipe(text);
    const Operation* operation = parsed ? Operations::find(message["op"].asString()) : nullptr;
    const char* problem = operation ? checkFields(*operation, message, &fields) : nullptr;
    if (!parsed) {
        answer = failed(TEXT("The request is malformed."), error);
    } else if (!operation) {
        answer = failed(TEXT("The request is not known."));
    } else {
        name = operation->name;
        if (problem) answer = failed(problem);
        else if (operation->administrator && !authorized(caller))
            answer = refusal("auth_required", TEXT("The password of an administrator is needed."));
        else answer = operation->run(*this, caller, message, progress);
    }
    message.wipe();
    if (name != "status") {
        std::string outcome = "ok";
        if (!answer["ok"].asBool()) {
            outcome = answer["code"].asString() + ": " + answer["error"].asString();
            if (answer.has("detail")) outcome += " (" + answer["detail"].asString() + ")";
        }
        base::logInfo("%s%s, by %s (uid %u, pid %d): %s", name.c_str(), fields.c_str(),
                      caller.name.empty() ? "?" : caller.name.c_str(), static_cast<unsigned>(caller.uid),
                      static_cast<int>(caller.pid), outcome.c_str());
    }
    return answer;
}

// --- Passwords ------------------------------------------------------------------------

static uint64_t delayMs(unsigned failures, unsigned free)
{
    if (failures < free) return 0;
    return std::min<uint64_t>(60, uint64_t{1} << std::min(failures - free, 6u)) * 1000;
}

Authority::Check Authority::checkPassword(const Caller& caller, const std::string& user, const std::string& password, int* wait)
{
    Account account;
    bool known = findAccount(user, &account);
    // One counter for the account, one for everything the caller tries.  Both
    // belong to the caller, so nobody can lock somebody else out.
    struct {
        std::string key;
        unsigned free;
    } counters[] = {
        {format("%u:%s", static_cast<unsigned>(caller.uid), known ? user.c_str() : "?"), 3},
        {format("%u:*", static_cast<unsigned>(caller.uid)), 6},
    };
    size_t count = caller.uid == 0 ? 1 : 2;     // the login window serves everybody
    {
        Lock lock(&attemptsMutex_);
        uint64_t now = platform_->now();
        for (size_t i = 0; i < count; i++) {
            Attempts& a = attempts_[counters[i].key];
            if (a.blockedUntil <= now) continue;
            *wait = static_cast<int>((a.blockedUntil - now + 999) / 1000);
            return Throttled;
        }
        for (size_t i = 0; i < count; i++) {
            Attempts& a = attempts_[counters[i].key];
            if (now - a.last > 15 * 60 * 1000) a.failures = 0;
            a.failures++;
            a.last = now;
            a.blockedUntil = now + delayMs(a.failures, counters[i].free);
        }
    }

    // An unknown name takes as long as a wrong password.
    static pthread_mutex_t dummyMutex = PTHREAD_MUTEX_INITIALIZER;
    static std::string dummy;
    if (!known) {
        Lock lock(&dummyMutex);
        char setting[CRYPT_OUTPUT_SIZE], hash[CRYPT_OUTPUT_SIZE];
        if (dummy.empty() && crypt_gensalt(nullptr, 0, setting) && crypt_r("-", setting, hash)) dummy = hash;
        account.hash = dummy;
    }
    bool good = crypt_verify(password.c_str(), account.hash.c_str()) == 1 && known;
    base::wipe(&account.hash);
    if (!good) return Bad;

    Lock lock(&attemptsMutex_);
    unsigned forgiven = attempts_[counters[0].key].failures;    // with this attempt
    attempts_.erase(counters[0].key);
    if (count > 1) {
        Attempts& a = attempts_[counters[1].key];
        a.failures -= std::min(a.failures, forgiven);
        if (a.failures < counters[1].free) a.blockedUntil = 0;
    }
    return Good;
}

Json Authority::passwordAnswer(Check check, int wait)
{
    if (check == Good) return success();
    if (check == Bad) return refusal("denied", TEXT("The password is not correct."));
    Json answer = refusal("throttled", TEXT("Too many attempts. Please wait a moment."));
    answer.set("retry_after", wait);
    return answer;
}

bool Authority::authorized(const Caller& caller)
{
    if (caller.uid == 0) return true;
    // Membership is looked up again: it may have been withdrawn.
    return caller.authorizedUntil > platform_->now() && isAdministrator(caller.authorizedAs);
}

Json Authority::verify(Caller& caller, const Json& m)
{
    const std::string& user = m["user"].asString();
    if (caller.uid != 0 && (caller.name.empty() || user != caller.name))
        return refusal("denied", TEXT("Only your own password can be checked."));
    int wait = 0;
    Check check = checkPassword(caller, user, m["password"].asString(), &wait);
    return passwordAnswer(check, wait);
}

Json Authority::authorize(Caller& caller, const Json& m)
{
    std::string user = m["user"].asString(caller.name);
    if (caller.uid != 0) {
        if (!isAdministrator(user)) return refusal("denied", TEXT("This user is not an administrator."));
        int wait = 0;
        Check check = checkPassword(caller, user, m["password"].asString(), &wait);
        if (check != Good) return passwordAnswer(check, wait);
        caller.authorizedAs = user;
        caller.authorizedUntil = platform_->now() + kAuthorizedMs;
    }
    Json answer = success();
    answer.set("seconds", static_cast<int>(kAuthorizedMs / 1000));
    return answer;
}

Json Authority::status(Caller& caller)
{
    Json answer = success();
    bool yes = authorized(caller);
    uint64_t now = platform_->now();
    answer.set("user", caller.name);
    answer.set("admin", caller.uid == 0 || isAdministrator(caller.name));
    answer.set("authorized", yes);
    answer.set("seconds", yes && caller.authorizedUntil > now ? static_cast<int64_t>((caller.authorizedUntil - now) / 1000) : 0);
    return answer;
}

Json Authority::userPassword(Caller& caller, const Json& m)
{
    const std::string& name = m["name"].asString();
    if (caller.uid != 0 && name == caller.name) {
        // An open session is not enough, not even an administrator's.
        int wait = 0;
        Check check = checkPassword(caller, name, m["old"].asString(), &wait);
        if (check != Good) return passwordAnswer(check, wait);
    } else if (!authorized(caller)) {
        return refusal("auth_required", TEXT("The password of an administrator is needed."));
    }
    return result(setPassword(name, m["new"].asString()));
}

Json Authority::userFullName(Caller& caller, const Json& m)
{
    const std::string& name = m["name"].asString();
    if (name != caller.name && !authorized(caller))
        return refusal("auth_required", TEXT("The password of an administrator is needed."));
    return result(setFullName(name, m["full_name"].asString()));
}

Json Authority::userRemove(Caller& caller, const Json& m)
{
    const std::string& name = m["name"].asString();
    Account account;
    if (!findAccount(name, &account)) return failed(TEXT("There is no such user."));
    if (account.uid == caller.uid) return failed(TEXT("You cannot remove yourself."));
    for (const struct si_proc& p : platform_->processes())
        if (p.uid == account.uid && p.state != 'Z') return failed(TEXT("This user is logged in."));
    return result(removeAccount(name, m["delete_home"].asBool(false)));
}

}  // namespace authd
