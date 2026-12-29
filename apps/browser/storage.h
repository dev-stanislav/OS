#pragma once
#include <atomic>
#include <base/json.h>
#include <pthread.h>

namespace ripple
{
// The persistent store is shared by all tabs. Each tab owns a separate
// session store. Pages can only name keys within their own bucket.
class WebStorage
{
public:
    explicit WebStorage(bool persistent = false);
    ~WebStorage();
    base::Json access(const std::string& origin, const std::string& operation,
                      const std::string& key, const std::string& value);
    bool flush();
    bool pending() const { return modified.load(); }

private:
    struct Bucket {
        size_t bytes = 0;
        base::Json data = base::Json::object();
    };
    std::string path;
    std::map<std::string, Bucket> buckets;
    size_t used = 0;
    std::atomic<bool> modified{false};
    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
};
}
