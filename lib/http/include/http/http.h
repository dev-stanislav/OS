// HTTP/1.1 client with HTTPS, redirects, compression, cookies and kept
// connections; proxies are left out on purpose.  All functions may be called
// from several threads.  All calls block: use mk::runAsync() in applications.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace http {

// Always in normal form: lower-case scheme and host, international names in
// Punycode ("xn--…"), dot segments resolved, unsafe characters percent-encoded.
// A user name in the text ("user@host") is dropped.
struct Url {
    std::string scheme, host, path = "/", query, fragment;     // query without '?'
    int port = 0;                                               // 0 = default
    // Needs an absolute URL; other schemes than http(s) are taken apart, too.
    static bool parse(std::string_view text, Url* out);
    // RFC 3986; the result has an empty scheme when the reference is invalid.
    Url resolve(std::string_view reference) const;
    std::string str(bool withFragment = true) const;
    int effectivePort() const { return port ? port : scheme == "https" ? 443 : 80; }
};

using Headers = std::vector<std::pair<std::string, std::string>>;

enum class ErrorKind {
    None,
    Url,                // malformed URL or invalid request
    Unsupported,        // not http or https
    Resolve,            // host name not found
    Connect,            // no connection to any address
    Timeout,
    Certificate,        // the server could not prove its identity
    Tls,                // any other failure of the encryption
    Network,            // connection lost
    Protocol,           // the server does not speak proper HTTP
    Truncated,          // the body ended too early
    Encoding,           // damaged gzip or deflate data
    TooLarge,           // more than maxBody
    Redirect,           // too many, or from https to http
    Cancelled,          // a callback returned false
    File,               // download(): the file can not be written
};

struct Response;
struct Request {
    std::string method = "GET";
    std::string url;
    // Replace the headers sent by default; an empty value removes the default.
    // Content-Length, Transfer-Encoding and Connection are always our own.
    // With an own Accept-Encoding or Range the body is delivered undecoded.
    Headers headers;
    std::string body;
    int timeoutMs = 30000;                      // without any progress
    int maxRedirects = 8;                       // 0 = return the 3xx answer itself
    uint64_t maxBody = 32u << 20;               // of decoded data, else TooLarge
    // Receives the (decoded) body instead of Response::body; false = abort.
    // Only for 2xx answers: the text of error pages is always in Response::body.
    std::function<bool(const void* data, size_t size)> onData;
    // Bytes as transferred.  Also called about five times per second while
    // waiting for the network; false = abort.
    std::function<bool(uint64_t done, uint64_t total /* 0 = unknown */)> onProgress;
    // Status and headers of every answer, redirects included, before its body
    // is read; false = abort.
    std::function<bool(const Response&)> onHeaders;
    // For diagnosis: '*' = note, '>' = line sent, '<' = line received.
    std::function<void(char kind, std::string_view line)> onTrace;
    int totalMs = 0;                            // limit for everything, 0 = none
};
struct Response {
    // 0 = no complete answer, see error.  What arrived of the body and the
    // headers is still there.
    int status = 0;
    ErrorKind kind = ErrorKind::None;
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
// Writes to a temporary file next to `path` and renames it when complete.  When
// the connection breaks, the rest is requested again if the server can do that.
bool download(const std::string& url, const std::string& path, std::string* error,
              const std::function<bool(uint64_t, uint64_t)>& onProgress = {});
// The same with all options of a request (GET only) and the final answer.
bool download(const Request& request, const std::string& path, Response* response);

// Cookies for the browser: in memory, per process, public-suffix aware enough
// to refuse cookies for top-level domains.  Changing the file starts with the
// cookies stored in it.
void setCookieFile(const std::string& path);    // "" = memory only
void clearCookies();                            // in the file, too
// Kept connections; call it after the network configuration changed.
void closeIdleConnections();

}  // namespace http
