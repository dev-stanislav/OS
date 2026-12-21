// Repositories: configuration, signed indexes, cache, downloads.
#include "internal.h"

#include <archive/archive.h>
#include <base/system.h>
#include <http/http.h>

#include <algorithm>
#include <cerrno>
#include <ctime>

#include <sys/stat.h>
#include <unistd.h>

namespace pkg {

using base::Json;
using base::rootPath;

static bool remote(const std::string& url)
{
    return base::startsWith(url, "http://") || base::startsWith(url, "https://");
}
// The directory of a local repository, "" for others.
static std::string localPath(const std::string& url)
{
    std::string path = base::startsWith(url, "file://") ? base::percentDecode(url.substr(7)) : url;
    if (path.empty() || path[0] != '/') return "";
    std::string rooted = rootPath(path);
    return base::isDirectory(rooted) ? rooted : path;
}
static bool validName(const std::string& name)
{
    return !name.empty() && name.size() <= 60 && base::utf8Valid(name) &&
           std::none_of(name.begin(), name.end(),
                        [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
}
static std::string cacheDir(const std::string& repository)
{
    return rootPath(kCache) + "/index-" + base::percentEncode(repository, "");
}

std::vector<Repository> Manager::repositories() const
{
    std::vector<Repository> list;
    std::string text, path = rootPath(kRepositories);
    Json j;
    if (!base::readFile(path, &text, 1 << 20)) {
        if (base::isDirectory(rootPath(kSystemRepository))) list.push_back({"MiniOS", kSystemRepository, true});
        return list;
    }
    if (!Json::parse(text, &j)) return list;
    for (const Json& r : j["repositories"].items()) {
        Repository item{r["name"].asString(), r["url"].asString(), r["enabled"].asBool(true)};
        if (validName(item.name) && (remote(item.url) || !localPath(item.url).empty())) list.push_back(item);
    }
    return list;
}

bool Manager::setRepositories(const std::vector<Repository>& list, std::string* error)
{
    std::vector<Json> items;
    for (size_t i = 0; i < list.size(); i++) {
        const Repository& r = list[i];
        http::Url url;
        if (!validName(r.name)) return set(error, "invalid repository name");
        if (remote(r.url) ? !http::Url::parse(r.url, &url) : localPath(r.url).empty())
            return set(error, r.url + ": expected an http(s):// address or a directory");
        for (size_t k = 0; k < i; k++)
            if (list[k].name == r.name) return set(error, r.name + ": this repository exists already");
        items.push_back(Json::object({{"name", r.name}, {"url", r.url}, {"enabled", r.enabled}}));
    }
    std::string path = rootPath(kRepositories);
    loaded_ = false;
    base::makeDirs(rootPath(kRoot));
    return base::writeFile(path, Json::object({{"repositories", Json::array(items)}}).dump(true)) ||
           set(error, errnoText(path));
}

// The verified text of the index.
bool Manager::fetchIndex(const Repository& r, bool force, std::string* text, std::string* error)
{
    std::string signature, local = localPath(r.url), cache = cacheDir(r.name);
    auto check = [&](const std::string& data, const std::string& sig) {
        Trust trust = checkSignature(data, sig);
        return trust == Trust::Trusted ||
               set(error, r.name + ": the index is refused: " + trustText(trust));
    };
    if (!local.empty()) {
        if (!base::readFile(local + "/index.json", text, 64u << 20) ||
            !base::readFile(local + "/index.json.sig", &signature, 64 << 10))
            return set(error, r.name + ": " + errnoText(local + "/index.json"));
        return check(*text, signature);
    }

    std::string cached;
    struct stat st;
    bool have = base::readFile(cache + "/index.json", &cached, 64u << 20) &&
                base::readFile(cache + "/index.json.sig", &signature, 64 << 10) &&
                checkSignature(cached, signature) == Trust::Trusted &&
                stat((cache + "/index.json.sig").c_str(), &st) == 0;
    int64_t age = have ? static_cast<int64_t>(time(nullptr)) - st.st_mtime : 0;
    if (have && !force && age >= 0 && age < 6 * 3600) {
        *text = std::move(cached);
        return true;
    }
    if (!canModify()) {
        if (!have) return set(error, r.name + ": no index yet, an administrator has to run \"minipkg update\"");
        *text = std::move(cached);
        return true;
    }

    std::string base = r.url, problem;
    while (base::endsWith(base, "/")) base.pop_back();
    http::Request request;
    request.maxBody = 64u << 20;
    request.url = base + "/index.json";
    http::Response index = http::fetch(request);
    request.url = base + "/index.json.sig";
    request.maxBody = 64 << 10;
    http::Response sig;
    if (index.ok()) sig = http::fetch(request);
    if (!index.ok() || !sig.ok()) {
        const http::Response& bad = index.ok() ? sig : index;
        problem = bad.status ? "HTTP " + std::to_string(bad.status) + " " + bad.reason : bad.error;
    } else if (checkSignature(index.body, sig.body) != Trust::Trusted) {
        problem = std::string("the index is refused: ") + trustText(checkSignature(index.body, sig.body));
    } else if (have) {
        // An old index with a valid signature could hide security updates.
        Json before, now;
        if (Json::parse(cached, &before) && Json::parse(index.body, &now) &&
            now["generated"].asInt() < before["generated"].asInt())
            problem = "the server offers an older index than before";
    }
    if (!problem.empty()) {
        if (!have) return set(error, r.name + ": " + problem);
        warnings_.push_back(r.name + ": " + problem + "; the stored index is used");
        *text = std::move(cached);
        return true;
    }
    *text = std::move(index.body);
    if (!base::makeDirs(cache) || !base::writeFile(cache + "/index.json", *text) ||
        !base::writeFile(cache + "/index.json.sig", sig.body))
        warnings_.push_back(r.name + ": the index could not be stored");
    return true;
}

bool Manager::load(bool force)
{
    if (loaded_ && !force) return true;
    available_.clear();
    warnings_.clear();
    Version system;
    std::string architecture = systemArchitecture();
    Version::parse(systemVersion(), &system);
    size_t good = 0, enabled = 0;
    for (const Repository& r : repositories()) {
        std::string text, error;
        Json j;
        if (!r.enabled) continue;
        enabled++;
        if (!fetchIndex(r, force, &text, &error)) {
            warnings_.push_back(error);
            continue;
        }
        if (!Json::parse(text, &j, &error) || j["format"].asString() != "minipkg-index-1") {
            warnings_.push_back(r.name + ": the index has an unknown format");
            continue;
        }
        good++;
        for (const Json& p : j["packages"].items()) {
            Available a;
            Version minimum;
            std::string clean;
            if (!parseManifest(p, false, &a.manifest, &error)) {
                warnings_.push_back(r.name + ": " + error);
                continue;
            }
            a.repository = r.name;
            a.file = p["file"].asString();
            a.sha256 = p["sha256"].asString();
            a.size = static_cast<uint64_t>(std::max<int64_t>(p["size"].asInt(), 0));
            a.icon = p["icon"].asString();
            if (!archive::safeName(a.file, &clean) || clean != a.file || a.sha256.size() != 64 ||
                !a.size) {
                warnings_.push_back(r.name + ": " + a.manifest.id + ": invalid entry");
                continue;
            }
            Version::parse(a.manifest.minimumSystem, &minimum);
            if ((a.manifest.architecture != "any" && a.manifest.architecture != architecture) ||
                compare(minimum, system) > 0)
                continue;
            available_.push_back(std::move(a));
        }
    }
    // The first repository in the list wins for equal versions.
    std::stable_sort(available_.begin(), available_.end(), [](const Available& a, const Available& b) {
        if (a.manifest.id != b.manifest.id) return a.manifest.id < b.manifest.id;
        return compare(a.manifest.parsedVersion, b.manifest.parsedVersion) > 0;
    });
    loaded_ = true;
    return good == enabled;
}

std::vector<Available> Manager::versions(const std::string& id) const
{
    std::vector<Available> list;
    for (const Available& a : available_)
        if (a.manifest.id == id) list.push_back(a);
    return list;
}
bool Manager::newest(const std::string& id, Available* out) const
{
    const Available* best = nullptr;
    for (const Available& a : available_) {
        if (a.manifest.id != id) continue;
        if (!best) best = &a;
        if (a.manifest.parsedVersion.prerelease.empty()) { best = &a; break; }
    }
    if (best) *out = *best;
    return best;
}
std::vector<Available> Manager::available() const
{
    std::vector<Available> list;
    for (size_t i = 0; i < available_.size(); i++)
        if (!i || available_[i].manifest.id != available_[i - 1].manifest.id) {
            Available a;
            newest(available_[i].manifest.id, &a);
            list.push_back(std::move(a));
        }
    std::stable_sort(list.begin(), list.end(), [](const Available& a, const Available& b) {
        return base::naturalCompare(a.manifest.name, b.manifest.name) < 0;
    });
    return list;
}
std::vector<Available> Manager::search(const std::string& query) const
{
    std::vector<Available> list;
    for (const Available& a : available()) {
        const Manifest& m = a.manifest;
        std::string text = m.id + "\n" + m.name + "\n" + m.summary + "\n" + m.category + "\n" +
                           m.developer + "\n" + m.description + "\n" +
                           base::join(m.json["keywords"].strings(), "\n");
        bool all = true;
        for (const std::string& word : base::split(query, ' ', false)) all = all && base::matches(text, word);
        if (all) list.push_back(a);
    }
    return list;
}

// Path of the verified .mpk file, downloaded when necessary.
bool Manager::obtain(const Available& a, const Options& options, std::string* path, std::string* error)
{
    Event event{"download", a.manifest.id, 0, a.size};
    for (const Repository& r : repositories()) {
        if (r.name != a.repository) continue;
        std::string local = localPath(r.url);
        if (!local.empty()) {
            *path = local + "/" + a.file;
            break;
        }
        std::string directory = rootPath(kCache) + "/packages", problem;
        *path = directory + "/" + a.sha256 + ".mpk";
        if (base::exists(*path) && fileHash(*path) == a.sha256) return true;
        std::string base = r.url;
        while (base::endsWith(base, "/")) base.pop_back();
        bool cancelled = false, tooLarge = false;
        if (!base::makeDirs(directory)) return set(error, errnoText(directory));
        bool ok = http::download(base + "/" + base::percentEncode(a.file), *path, &problem,
                                 [&](uint64_t done, uint64_t) {
            event.done = done;
            tooLarge = done > a.size;
            cancelled = options.onProgress && !options.onProgress(event);
            return !tooLarge && !cancelled;
        });
        if (cancelled) return set(error, "cancelled");
        if (!ok && !tooLarge) return set(error, a.manifest.id + ": download failed: " + problem);
        break;
    }
    if (path->empty()) return set(error, a.manifest.id + ": its repository was removed");
    if (!base::exists(*path)) return set(error, errnoText(*path));
    if (fileHash(*path) != a.sha256) {
        if (base::startsWith(*path, rootPath(kCache) + "/")) unlink(path->c_str());
        return set(error, a.manifest.id + ": the file differs from the signed index of " + a.repository);
    }
    event.done = a.size;
    return !options.onProgress || options.onProgress(event) || set(error, "cancelled");
}

}  // namespace pkg
