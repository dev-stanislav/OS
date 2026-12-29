#include "storage.h"
#include <base/files.h>
#include <base/strings.h>
#include <cstdlib>

namespace ripple
{
namespace
{
struct Lock {
    pthread_mutex_t* mutex;
    explicit Lock(pthread_mutex_t& m) : mutex(&m) { pthread_mutex_lock(mutex); }
    ~Lock() { pthread_mutex_unlock(mutex); }
};
constexpr size_t siteLimit = 64u << 10, totalLimit = 1u << 20;
}

WebStorage::WebStorage(bool persistent)
{
    if (!persistent) return;
    path = base::appDataDir("browser") + "/storage.json";
    std::string text;
    base::Json saved;
    if (!base::readFile(path, &text, 8u << 20) || !base::Json::parse(text, &saved) || !saved.isObject()) return;
    for (const auto& origin : saved.members())
        for (const auto& pair : origin.second.members())
            if (pair.second.isString()) access(origin.first, "set", pair.first, pair.second.asString());
    modified.store(false);
}
WebStorage::~WebStorage()
{
    flush();
    pthread_mutex_destroy(&mutex);
}

base::Json WebStorage::access(const std::string& origin, const std::string& op,
                              const std::string& key, const std::string& value)
{
    Lock lock(mutex);
    if (origin.empty() || origin.size() > 4096) return {};
    auto it = buckets.find(origin);
    if (op == "length") return it == buckets.end() ? 0 : int(it->second.data.size());
    if (op == "get") return it == buckets.end() ? base::Json{} : it->second.data[key];
    if (op == "key") {
        size_t i = std::strtoul(key.c_str(), nullptr, 10);
        if (it == buckets.end() || i >= it->second.data.size()) return {};
        return it->second.data.members()[i].first;
    }
    if (op == "clear") {
        if (it != buckets.end()) {
            used -= it->second.bytes;
            buckets.erase(it);
            modified.store(true);
        }
        return {};
    }
    if (op == "remove") {
        if (it == buckets.end() || !it->second.data.has(key)) return {};
        auto& bucket = it->second;
        size_t bytes = key.size() + bucket.data[key].asString().size() + 8;
        bucket.data.erase(key);
        used -= bytes;
        bucket.bytes -= bytes;
        if (!bucket.bytes) buckets.erase(it);
        modified.store(true);
        return {};
    }
    if (op != "set") return {};
    size_t bytes = key.size() + value.size() + 8;
    if (bytes > siteLimit || !base::utf8Valid(key) || !base::utf8Valid(value)) return false;
    if (it == buckets.end() && (buckets.size() >= 128 || used + bytes > totalLimit)) return false;
    auto& bucket = buckets[origin];
    const auto& before = bucket.data[key];
    if (before.isString() && before.asString() == value) return true;
    if (!before.isString() && bucket.data.size() >= 256) return false;
    size_t old = before.isString() ? key.size() + before.asString().size() + 8 : 0;
    if (used - old + bytes > totalLimit || bucket.bytes - old + bytes > siteLimit) return false;
    bucket.data.set(key, value);
    bucket.bytes = bucket.bytes - old + bytes;
    used = used - old + bytes;
    modified.store(true);
    return true;
}

bool WebStorage::flush()
{
    if (path.empty() || !modified.load()) return true;
    base::Json snapshot = base::Json::object();
    {
        Lock lock(mutex);
        for (const auto& item : buckets)
            snapshot.set(item.first, item.second.data);
        modified.store(false);
    }
    if (base::writeFile(path, snapshot.dump(), 0600)) return true;
    modified.store(true);
    return false;
}
}
