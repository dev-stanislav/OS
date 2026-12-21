// HTTP/1.1 client with HTTPS, redirects, compression and proxies left out on
// purpose.  All calls block: use mk::runAsync() in applications.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace http {

struct Url {
    std::string scheme, host, path = "/", query, fragment;     // query without '?'
    int port = 0;                                               // 0 = default
    static bool parse(std::string_view text, Url* out);
    Url resolve(std::string_view reference) const;              // RFC 3986
    std::string str(bool withFragment = true) const;
    int effectivePort() const { return port ? port : scheme == "https" ? 443 : 80; }
};

using Headers = std::vector<std::pair<std::string, std::string>>;

struct Request {
    std::string method = "GET";
    std::string url;
    Headers headers;
    std::string body;
    int timeoutMs = 30000;                      // without any progress
    int maxRedirects = 8;
    uint64_t maxBody = 32u << 20;
    // Receives the (decoded) body instead of Response::body; false = abort.
    std::function<bool(const void* data, size_t size)> onData;
    std::function<bool(uint64_t done, uint64_t total /* 0 = unknown */)> onProgress;
};
struct Response {
    int status = 0;                             // 0 = no answer, see error
    std::string error;                          // readable
    std::string reason;
    Headers headers;
    std::string body;
    std::string url;                            // after redirects
    bool secure = false;
    std::string cipher, certificateSubject, certificateIssuer;
    std::string header(std::string_view name) const;    // case-insensitive, "" = none
    std::string contentType() const;                    // without parameters, lower case
    std::string charset() const;
    bool ok() const { return status >= 200 && status < 300; }
};
Response fetch(const Request& request);
inline Response get(std::string url) { Request r; r.url = std::move(url); return fetch(r); }
// Writes to a temporary file next to `path` and renames it when complete.
bool download(const std::string& url, const std::string& path, std::string* error,
              const std::function<bool(uint64_t, uint64_t)>& onProgress = {});

// Cookies for the browser: in memory, per process, public-suffix aware enough
// to refuse cookies for top-level domains.
void setCookieFile(const std::string& path);    // "" = memory only

}  // namespace http
