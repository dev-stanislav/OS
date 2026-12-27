// Machine-wide settings, services, power and packages.
#include "authd.h"

#include <base/files.h>
#include <base/prefs.h>
#include <base/strings.h>

#include <sys/stat.h>

#include <cerrno>
#include <cstring>

namespace authd {

using base::format;
using base::rootPath;

static const char kNotSaved[] = TEXT("The setting could not be saved.");

// nullptr when init has done it.
static const char* initProblem(const std::string& answer, std::string* detail)
{
    if (answer == "ok") return nullptr;
    *detail = answer;
    return answer.empty() ? TEXT("The service manager does not answer.") : TEXT("The service manager refused the request.");
}

Json Authority::power(const Json& m)
{
    // init stops the services and unmounts the disks.
    const std::string& action = m["action"].asString();
    if (action != "restart" && action != "off") return failed(TEXT("The request is malformed."));
    std::string detail;
    const char* problem = initProblem(platform_->init(action == "restart" ? "reboot" : "poweroff"), &detail);
    return problem ? failed(problem, detail) : success();
}

Json Authority::timeSet(const Json& m)
{
    int64_t t = m["unix"].asInt();
    if (t < 1577836800 || t >= 4102444800) return failed(TEXT("The date must be between 2020 and 2100."));
    if (!platform_->setTime(t)) return failed(TEXT("The clock could not be set."), std::strerror(errno));
    return success();
}

Json Authority::timezoneSet(const Json& m)
{
    const std::string& zone = m["zone"].asString();
    bool plain = !zone.empty() && zone.size() <= 64 && zone[0] != '/' && !base::contains(zone, "..");
    for (char c : zone)
        plain = plain && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || std::strchr("/_+-", c));
    if (!plain || !platform_->timezoneExists(zone)) return failed(TEXT("The time zone is not known."));
    // Read by tzset() in every program.
    if (!base::writeFile(rootPath("/Library/Preferences/timezone"), zone + "\n"))
        return failed(kNotSaved, std::strerror(errno));
    return success();
}

Json Authority::hostnameSet(const Json& m)
{
    const std::string& name = m["name"].asString();
    bool valid = !name.empty() && name.size() <= 63 && name.front() != '-' && name.back() != '-';
    for (char c : name)
        valid = valid && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-');
    if (!valid) return failed(TEXT("The computer name may contain a-z, 0-9 and “-” in the middle."));
    if (!base::writeFile(rootPath("/System/Config/hostname"), name + "\n")) return failed(kNotSaved, std::strerror(errno));
    if (!platform_->setHostname(name)) return failed(TEXT("The new name will be used after a restart."), std::strerror(errno));
    return success();
}

// --- Network ------------------------------------------------------------------------

static bool parseAddress(const std::string& text, uint32_t* out)
{
    std::vector<std::string> parts = base::split(text, '.');
    if (parts.size() != 4) return false;
    *out = 0;
    for (const std::string& part : parts) {
        int64_t n;
        if (part.empty() || part.size() > 3 || part[0] == '-' || part[0] == '+' || (part[0] == '0' && part.size() > 1) ||
            !base::parseInt(part, &n) || n > 255)
            return false;
        *out = *out << 8 | static_cast<uint32_t>(n);
    }
    return true;
}
static bool isHost(uint32_t a)          // something a computer can have
{
    uint32_t first = a >> 24;
    return first != 0 && first != 127 && first < 224;
}

Json Authority::networkSet(const Json& m)
{
    const std::string &interface = m["interface"].asString(), &mode = m["mode"].asString();
    bool found = false;
    for (const struct si_netif& i : platform_->interfaces())
        found = found || (!(i.flags & 1) && interface == std::string(i.name, strnlen(i.name, sizeof(i.name))));
    if (!found) return failed(TEXT("There is no such network interface."));

    // networkd watches the file and applies it: docs/NETWORK.md.
    std::map<std::string, std::string> set = {{interface + ".mode", mode}};
    std::vector<std::string> removed;
    auto put = [&](const char* key, const std::string& value) {
        if (value.empty()) removed.push_back(interface + "." + key);
        else set[interface + "." + key] = value;
    };
    const std::string &address = m["address"].asString(), &mask = m["netmask"].asString(),
                      &gateway = m["gateway"].asString(), &dns = m["dns"].asString();
    uint32_t a = 0, n = 0, g = 0, d = 0;
    if (mode == "static") {
        if (!parseAddress(address, &a) || !isHost(a)) return failed(TEXT("The address is not valid."));
        // Ones, then zeros; at least two hosts.
        if (!parseAddress(mask, &n) || (~n & (~n + 1)) || n < 0xFF000000u || n > 0xFFFFFFFCu)
            return failed(TEXT("The subnet mask is not valid."));
        if (!(a & ~n) || !(~a & ~n)) return failed(TEXT("The address is not valid."));
        if (!gateway.empty() && (!parseAddress(gateway, &g) || !isHost(g) || (g & n) != (a & n) || g == a))
            return failed(TEXT("The router must have another address in the same network."));
    } else if (mode != "dhcp" && mode != "off") {
        return failed(TEXT("The request is malformed."));
    } else if (!address.empty() || !mask.empty() || !gateway.empty()) {
        return failed(TEXT("The request is malformed."));
    }
    if (!dns.empty() && (!parseAddress(dns, &d) || !isHost(d)))
        return failed(TEXT("The address of the name server is not valid."));
    int64_t mtu = m["mtu"].asInt(0);
    if (mtu && (mtu < 576 || mtu > 65535)) return failed(TEXT("The packet size is not valid."));
    put("address", address.empty() ? "" : address + format("/%d", __builtin_popcount(n)));
    removed.push_back(interface + ".netmask");
    put("gateway", gateway);
    put("dns", dns);
    put("mtu", mtu ? format("%d", static_cast<int>(mtu)) : "");

    base::Prefs prefs("network", rootPath("/"));
    if (!prefs.apply(set, removed)) return failed(kNotSaved, std::strerror(errno));
    bool running = false;
    for (const struct si_proc& p : platform_->processes()) running = running || !std::strcmp(p.name, "networkd");
    Json answer = success();
    answer.set("applied", running);             // false: with the next start of networkd
    return answer;
}

Json Authority::prefsSet(const Json& m)
{
    // Not every file there belongs to programs that expect this format.
    static const char* const domains[] = {"appearance", "desktop", "input", "display", "sound",
                                          "locale", "notifications", "security", "documents"};
    const std::string &domain = m["domain"].asString(), &key = m["key"].asString();
    bool known = false;
    for (const char* d : domains) known = known || domain == d;
    if (!known) return failed(TEXT("These settings cannot be changed for all users."));
    base::Prefs prefs(domain, rootPath("/"));
    bool ok = m.has("value") ? prefs.set(key.c_str(), m["value"].asString()) : prefs.remove(key.c_str());
    return ok ? success() : failed(kNotSaved, std::strerror(errno));
}

Json Authority::service(const Json& m)
{
    const std::string &name = m["name"].asString(), &action = m["action"].asString();
    if (action != "start" && action != "stop" && action != "restart") return failed(TEXT("The request is malformed."));
    bool valid = !name.empty() && name.size() < 32;     // one word of the protocol of init
    for (char c : name) valid = valid && c > ' ' && c < 0x7F && c != '/';
    if (!valid) return failed(TEXT("There is no such service."));
    std::string detail;
    const char* problem = initProblem(platform_->init(action + " " + name), &detail);
    return problem ? failed(problem, detail) : success();
}

// --- Packages ---------------------------------------------------------------------------

static bool validPackageName(const std::string& id)
{
    if (id.empty() || id.size() > 200 || !((id[0] >= 'a' && id[0] <= 'z') || (id[0] >= '0' && id[0] <= '9'))) return false;
    for (char c : id)                           // "name" or "name@range"
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || std::strchr("._-@^~=<>*| +", c)))
            return false;
    return true;
}

Json Authority::package(const Json& m, const Progress& progress)
{
    const std::string &operation = m["op"].asString(), &path = m["path"].asString(), &id = m["id"].asString();
    std::vector<std::string> argv = {rootPath("/System/Commands/minipkg"), "--json"};
    if (m["allow_unsigned"].asBool()) argv.push_back("--allow-unsigned");
    if (m["allow_downgrade"].asBool()) argv.push_back("--allow-downgrade");
    if (!path.empty() == !id.empty() && operation != "update_apply") return failed(TEXT("The request is malformed."));
    if (!path.empty()) {
        struct stat st;
        if (path[0] != '/' || !base::endsWith(path, ".mpk") || stat(path.c_str(), &st) < 0 || !S_ISREG(st.st_mode))
            return failed(TEXT("This file is not a package."));
        argv.insert(argv.end(), {"install", path});
    } else if (operation == "update_apply") {
        argv.push_back("upgrade");
    } else if (!validPackageName(id)) {
        return failed(TEXT("The name of the package is not valid."));
    } else {
        argv.insert(argv.end(), {operation == "package_remove" ? "remove" : "install", id});
    }

    // One JSON object per line: {"event": "progress" | "warning" | "result", ...}
    std::string line;
    Json last;
    base::CommandOptions options;
    options.splitErrors = true;
    options.outputLimit = 0;
    options.onOutput = [&](const std::string& chunk) {
        for (char c : chunk) {
            if (c != '\n') {
                if (line.size() < (4u << 20)) line.push_back(c);
                continue;
            }
            Json event;
            if (Json::parse(line, &event) && event.isObject()) {
                std::string kind = event["event"].asString();
                if (kind == "result") last = event;
                else if (progress && !event.has("ok")) progress(event);
            }
            line.clear();
        }
    };
    Lock lock(&packagesMutex_);
    base::CommandResult result = platform_->run(argv, options);
    if (!last.isObject())
        return failed(TEXT("The package manager failed."), format("status %d %.300s", result.status, result.errors.c_str()));
    if (!last["ok"].asBool()) {
        Json answer = failed(TEXT("The package manager failed."));
        if (last["error"].isString()) answer.set("error", last["error"]);
        return answer;
    }
    Json answer = success();
    if (last.has("changes")) answer.set("changes", last["changes"]);
    return answer;
}

}  // namespace authd
