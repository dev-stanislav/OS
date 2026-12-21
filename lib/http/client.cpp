// fetch() and download().
#include "internal.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef MINIOS_VERSION
#define MINIOS_VERSION "0"
#endif

namespace http {
using namespace detail;

namespace {

bool isRedirect(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}
bool isIdempotent(std::string_view method) {
    return method == "GET" || method == "HEAD" || method == "PUT" || method == "DELETE" || method == "OPTIONS";
}
bool sameOrigin(const Url& a, const Url& b) {
    return a.scheme == b.scheme && a.host == b.host && a.effectivePort() == b.effectivePort();
}

// One request and its answer, without redirects.
class Exchange {
public:
    Exchange(const Request& request, Control* control) : request_(request), control_(control) {}
    Url url;
    std::string method;
    bool sendBody = true;               // false after a redirect turned POST into GET
    bool foreign = false;               // another origin than the caller addressed

    bool run(Response* out, bool follow);
    Failure failure;
private:
    std::string head(bool* decode) const;
    bool talk(Stream* stream, const std::string& text, Response* out, bool follow, bool* silent, bool* keep);
    bool receive(BodyReader* body, Response* out, bool discard, bool decode);
    const Request& request_;
    Control* control_;
    Reader* reader_ = nullptr;
    int keepSeconds_ = 30;
    bool decode_ = false;
};

// True for headers with secrets for the original server only.
bool isPrivate(std::string_view name) {
    return equalNoCase(name, "Authorization") || equalNoCase(name, "Cookie") ||
           equalNoCase(name, "Proxy-Authorization") || equalNoCase(name, "Host");
}

std::string Exchange::head(bool* decode) const {
    std::string target = url.path + (url.query.empty() ? "" : "?" + url.query);
    std::string text = method + " " + target + " HTTP/1.1\r\n";
    std::string host = url.host + (url.port ? ":" + std::to_string(url.port) : "");
    const bool body = sendBody && !request_.body.empty();
    const std::string cookies = cookiesFor(url);
    // The caller's version replaces ours; an empty one removes it.
    auto standard = [&](const char* name, const std::string& value) {
        const std::string* own = findHeader(request_.headers, name);
        if (!value.empty() && (!own || (foreign && isPrivate(name))))
            text += std::string(name) + ": " + value + "\r\n";
    };
    *decode = !findHeader(request_.headers, "Accept-Encoding") && !findHeader(request_.headers, "Range");
    standard("Host", host);
    standard("User-Agent", "MiniOS/" MINIOS_VERSION);
    standard("Accept", "*/*");
    if (*decode) standard("Accept-Encoding", "gzip, deflate");
    standard("Cookie", cookies);
    if (body) standard("Content-Type", "application/octet-stream");
    for (const auto& [name, value] : request_.headers) {
        if (value.empty() || (foreign && isPrivate(name))) continue;
        if (equalNoCase(name, "Content-Length") || equalNoCase(name, "Transfer-Encoding") ||
            equalNoCase(name, "Connection") || (!sendBody && equalNoCase(name, "Content-Type")))
            continue;
        text += name + ": " + value + "\r\n";
    }
    if (body || (sendBody && (method == "POST" || method == "PUT" || method == "PATCH")))
        text += "Content-Length: " + std::to_string(sendBody ? request_.body.size() : 0) + "\r\n";
    return text + "Connection: keep-alive\r\n\r\n";
}

bool Exchange::run(Response* out, bool follow) {
    const std::string text = head(&decode_);
    // A kept connection may die at the very moment it is used again.  Repeating
    // the request is only safe when doing it twice changes nothing.
    std::unique_ptr<Stream> stream = isIdempotent(method) ? takeConnection(url) : nullptr;
    bool reused = stream != nullptr;
    for (;;) {
        if (stream) {
            stream->setControl(control_);
            if (reused && request_.onTrace) request_.onTrace('*', "Using the kept connection to " + url.host);
        } else {
            stream = openConnection(url, control_, request_.onTrace, &failure);
            if (!stream) return false;
        }
        out->secure = url.scheme == "https";
        out->cipher = stream->cipher;
        out->certificateSubject = stream->subject;
        out->certificateIssuer = stream->issuer;
        bool silent = false, keep = false;
        bool good = talk(stream.get(), text, out, follow, &silent, &keep);
        if (!good && silent && reused && failure.kind == ErrorKind::Network) {
            stream.reset();
            reused = false;
            failure = Failure();
            continue;
        }
        if (good && keep) keepConnection(url, std::move(stream), keepSeconds_);
        return good;
    }
}

bool Exchange::talk(Stream* stream, const std::string& text, Response* out, bool follow,
                    bool* silent, bool* keep) {
    const Trace& trace = request_.onTrace;
    std::unique_ptr<Reader> reader(new Reader(stream));
    reader_ = reader.get();
    if (trace) {
        std::string_view rest = text;
        while (rest.data()) {
            std::string_view line = cut(&rest, '\n');
            if (line.ends_with("\r")) trace('>', line.substr(0, line.size() - 1));
        }
    }
    bool sent = stream->write(text.data(), text.size()) &&
                (!sendBody || request_.body.empty() || stream->write(request_.body.data(), request_.body.size()));
    // When sending failed the server may still have said why ("413 Too Large").
    if (!sent && (errno == ETIMEDOUT || errno == ECANCELED)) return failure.fromErrno(url.host, "sending");

    Head head;
    for (int interim = 0;; interim++) {
        if (!readHead(reader_, &head, &failure, url.host, trace)) {
            *silent = reader_->received() == 0;
            return false;
        }
        if (head.status >= 200) break;
        if (head.status == 101 || interim == 8)
            return failure.set(ErrorKind::Protocol, url.host + " sent an unexpected answer");
    }
    storeCookies(url, head.headers);
    out->status = head.status;
    out->reason = head.reason;
    out->headers = std::move(head.headers);
    out->url = url.str();

    BodyReader body;
    body.host = url.host;
    head.headers = out->headers;
    const bool noBody = method == "HEAD" || head.status == 204 || head.status == 304;
    if (!body.begin(reader_, head, noBody, &failure)) return false;
    control_->done = 0;
    control_->total = body.length();
    if (request_.onHeaders && !request_.onHeaders(*out)) return failure.set(ErrorKind::Cancelled, "Cancelled");
    const bool discard = follow && isRedirect(head.status) && findHeader(out->headers, "Location");
    if (!receive(&body, out, discard, decode_)) return false;

    const std::string* connection = findHeader(out->headers, "Connection");
    const std::string options = connection ? lowerCase(*connection) : "";
    bool persistent = head.minor >= 1 ? options.find("close") == std::string::npos
                                      : options.find("keep-alive") != std::string::npos;
    // A 204 has no body.  A server that announces one all the same may send it,
    // and it would be taken for the beginning of the next answer.
    const std::string* length = findHeader(out->headers, "Content-Length");
    if (head.status == 204 && ((length && *length != "0") || findHeader(out->headers, "Transfer-Encoding")))
        persistent = false;
    if (const std::string* limits = findHeader(out->headers, "Keep-Alive")) {
        std::string_view rest = *limits;
        while (rest.data()) {
            std::string_view item = trim(cut(&rest, ','));
            uint64_t seconds;
            // One second less, because the server counts from an earlier moment.
            if (item.starts_with("timeout=") && parseNumber(item.substr(8), &seconds) && seconds < 60)
                keepSeconds_ = seconds > 1 ? (int)seconds - 1 : 0;
        }
    }
    *keep = sent && persistent && body.complete() && body.delimited() && reader_->empty();
    return true;
}

bool Exchange::receive(BodyReader* body, Response* out, bool discard, bool decode) {
    const bool ok = out->status >= 200 && out->status < 300;
    uint64_t delivered = 0;
    ErrorKind stopped = ErrorKind::None;
    if (discard) {
        // The text of a redirect is worth a small read to keep the connection.
        char buf[4096];
        for (size_t total = 0; total < 65536;) {
            ssize_t n = body->read(buf, sizeof(buf));
            if (n < 0) failure = Failure();
            if (n <= 0) break;
            total += (size_t)n;
        }
        return true;
    }
    std::string coding = lowerCase(out->header("Content-Encoding"));
    bool compressed = decode && (coding == "gzip" || coding == "x-gzip" || coding == "deflate");
    if (decode && !compressed && !coding.empty() && coding != "identity" && !body->complete())
        return failure.set(ErrorKind::Encoding, url.host + " uses an unknown compression: " + coding);

    Source source = [&](void* buf, size_t size) {
        ssize_t n = body->read(buf, size);
        if (n > 0) {
            control_->done += (uint64_t)n;
            if (!control_->keepGoing()) {
                failure.fromErrno(url.host, "receiving");
                return (ssize_t)-1;
            }
        }
        return n;
    };
    Sink sink = [&](const void* data, size_t size) {
        delivered += size;
        if (delivered > request_.maxBody) {
            stopped = ErrorKind::TooLarge;
            return false;
        }
        if (ok && request_.onData) {
            if (request_.onData(data, size)) return true;
            stopped = ErrorKind::Cancelled;
            return false;
        }
        out->body.append((const char*)data, size);
        return true;
    };
    Inflated result = Inflated::Ok;
    // Known to be too large: do not even start.
    if (!compressed && body->length() > request_.maxBody) {
        stopped = ErrorKind::TooLarge;
        result = Inflated::Stopped;
    } else if (compressed) {
        result = inflateStream(source, sink);
        char rest[4096];
        // Read to the end, so that the connection can be used again.
        for (int i = 0; result == Inflated::Ok && i < 16; i++) {
            ssize_t n = body->read(rest, sizeof(rest));
            if (n < 0) result = Inflated::SourceFailed;
            if (n <= 0) break;
        }
    } else {
        std::unique_ptr<char[]> buf(new char[65536]);
        for (;;) {
            ssize_t n = source(buf.get(), 65536);
            if (n == 0) break;
            if (n < 0) result = Inflated::SourceFailed;
            else if (!sink(buf.get(), (size_t)n)) result = Inflated::Stopped;
            if (result != Inflated::Ok) break;
        }
    }
    switch (result) {
    case Inflated::Ok: return true;
    case Inflated::SourceFailed: return false;
    case Inflated::Damaged: return failure.set(ErrorKind::Encoding, url.host + " sent damaged compressed data");
    case Inflated::Stopped: break;
    }
    if (stopped == ErrorKind::Cancelled) return failure.set(stopped, "Cancelled");
    return failure.set(stopped, "The answer of " + url.host + " is larger than allowed");
}

bool validRequest(const Request& request, std::string* error) {
    if (!isToken(request.method) || equalNoCase(request.method, "CONNECT") || equalNoCase(request.method, "TRACE")) {
        *error = "Invalid request method: " + request.method;
        return false;
    }
    for (const auto& [name, value] : request.headers) {
        bool good = isToken(name);
        for (char c : value) good &= c != '\r' && c != '\n' && c != 0;
        if (!good) {
            *error = "Invalid header: " + name;
            return false;
        }
    }
    return true;
}

Response failed(Response response, ErrorKind kind, std::string text) {
    response.status = 0;
    response.kind = kind;
    response.error = std::move(text);
    return response;
}

}  // namespace

std::string Response::header(std::string_view name) const {
    const std::string* value = findHeader(headers, name);
    return value ? *value : std::string();
}
std::string Response::contentType() const {
    const std::string value = header("Content-Type");
    return lowerCase(trim(std::string_view(value).substr(0, value.find(';'))));
}
std::string Response::charset() const {
    const std::string value = header("Content-Type");
    std::string_view rest = value;
    cut(&rest, ';');
    while (rest.data()) {
        std::string_view text = trim(cut(&rest, ';'));
        std::string_view name = trim(cut(&text, '='));
        text = trim(text);
        if (text.size() > 1 && text.front() == '"' && text.back() == '"') text = text.substr(1, text.size() - 2);
        if (equalNoCase(name, "charset")) return lowerCase(text);
    }
    return "";
}

Response fetch(const Request& request) {
    Response response;
    std::string error;
    Control control;
    control.timeoutMs = request.timeoutMs > 0 ? request.timeoutMs : 30000;
    control.deadline = request.totalMs > 0 ? nowMs() + request.totalMs : 0;
    control.progress = &request.onProgress;
    Exchange exchange(request, &control);
    exchange.method = request.method;
    if (!validRequest(request, &error)) return failed(response, ErrorKind::Url, error);
    if (!Url::parse(request.url, &exchange.url)) return failed(response, ErrorKind::Url, "Invalid URL: " + request.url);
    const Url first = exchange.url;
    const std::string fragment = first.fragment;
    for (int redirects = 0;; redirects++) {
        Url& url = exchange.url;
        response = Response();
        response.url = url.str();
        if (url.scheme != "http" && url.scheme != "https")
            return failed(response, ErrorKind::Unsupported, "Unsupported kind of URL: " + url.scheme);
        if (!exchange.run(&response, request.maxRedirects > 0))
            return failed(std::move(response), exchange.failure.kind, exchange.failure.text);
        const std::string location = response.header("Location");
        if (request.maxRedirects <= 0 || !isRedirect(response.status) || location.empty()) return response;

        Url next = url.resolve(location);
        if (next.scheme.empty())
            return failed(std::move(response), ErrorKind::Redirect, url.host + " redirects to an invalid address");
        if (redirects >= request.maxRedirects)
            return failed(std::move(response), ErrorKind::Redirect, "Too many redirects by " + url.host);
        if (url.scheme == "https" && next.scheme == "http")
            return failed(std::move(response), ErrorKind::Redirect,
                          url.host + " redirects from an encrypted to an unencrypted page: " + next.str());
        if (next.fragment.empty()) next.fragment = url.fragment;
        // RFC 9110, 15.4: 303 always becomes GET; 301 and 302 do so for POST.
        if ((response.status == 303 && exchange.method != "GET" && exchange.method != "HEAD") ||
            ((response.status == 301 || response.status == 302) && exchange.method == "POST")) {
            exchange.method = "GET";
            exchange.sendBody = false;
        }
        // Once elsewhere, always elsewhere: secrets do not come back either.
        exchange.foreign |= !sameOrigin(first, next);
        if (request.onTrace) request.onTrace('*', "Redirected to " + next.str());
        url = next;
    }
}

// --- downloads ---------------------------------------------------------------------
namespace {

int createTemporary(const std::string& path, std::string* name) {
    int fd = -1;
    for (int i = 0; i < 100 && fd < 0; i++) {
        *name = path + ".part" + (i ? std::to_string(i) : "");
        fd = open(name->c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
        if (fd < 0 && errno != EEXIST) break;
    }
    return fd;
}

// "bytes 100-199/1000"
bool parseContentRange(std::string_view text, uint64_t* start, uint64_t* total) {
    uint64_t end;
    *total = 0;
    if (text.size() < 6 || !equalNoCase(text.substr(0, 6), "bytes ")) return false;
    text = trim(text.substr(6));
    std::string_view range = cut(&text, '/');
    std::string_view from = cut(&range, '-');
    if (!parseNumber(from, start) || !parseNumber(range, &end) || end < *start) return false;
    return text == "*" || (parseNumber(text, total) && end < *total);
}

}  // namespace

bool download(const Request& request, const std::string& path, Response* response) {
    constexpr int kAttempts = 6;
    std::string temporary, validator;
    Response result;
    uint64_t offset = 0, total = 0;     // offset = bytes in the file
    int fileError = 0;
    int fd = createTemporary(path, &temporary);
    if (fd < 0) {
        *response = failed(result, ErrorKind::File, path + " can not be created: " + strerror(errno));
        return false;
    }
    const int64_t deadline = request.totalMs > 0 ? nowMs() + request.totalMs : 0;
    for (int attempt = 1;; attempt++) {
        const uint64_t resumeAt = validator.empty() ? 0 : offset;
        uint64_t before = offset;
        bool wrongRange = false;
        Request part = request;
        part.method = "GET";
        part.body.clear();
        std::erase_if(part.headers, [](const auto& h) {
            return equalNoCase(h.first, "Range") || equalNoCase(h.first, "If-Range") || equalNoCase(h.first, "Accept-Encoding");
        });
        // The file as it is on the server, not decompressed on the way.
        part.headers.emplace_back("Accept-Encoding", "identity");
        if (resumeAt) {
            part.headers.emplace_back("Range", "bytes=" + std::to_string(resumeAt) + "-");
            part.headers.emplace_back("If-Range", validator);
        }
        if (deadline) part.totalMs = deadline > nowMs() ? (int)(deadline - nowMs()) : 1;
        auto restart = [&] {
            offset = 0;
            if (ftruncate(fd, 0) < 0 || lseek(fd, 0, SEEK_SET) < 0) fileError = errno;
            return fileError == 0;
        };
        part.onHeaders = [&](const Response& r) {
            if (request.onHeaders && !request.onHeaders(r)) return false;
            if (!r.ok()) return true;
            if (r.status == 206) {
                uint64_t start;
                wrongRange = !resumeAt || !parseContentRange(r.header("Content-Range"), &start, &total) || start != resumeAt;
                return !wrongRange;
            }
            if (!restart()) return false;
            total = 0;
            parseNumber(r.header("Content-Length"), &total);
            // Only strong validators promise identical bytes.
            validator = r.header("ETag");
            if (validator.starts_with("W/")) validator.clear();
            if (validator.empty()) validator = r.header("Last-Modified");
            if (equalNoCase(r.header("Accept-Ranges"), "none")) validator.clear();
            return true;
        };
        part.onData = [&](const void* data, size_t size) {
            const char* p = (const char*)data;
            while (size) {
                ssize_t n = write(fd, p, size);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) {
                    fileError = n < 0 ? errno : ENOSPC;
                    return false;
                }
                p += n;
                size -= (size_t)n;
                offset += (uint64_t)n;
            }
            return true;
        };
        if (request.onProgress)
            part.onProgress = [&](uint64_t, uint64_t) { return request.onProgress(offset, total); };
        result = fetch(part);
        if (fileError) {
            result = failed(std::move(result), ErrorKind::File, path + " can not be written: " + strerror(fileError));
            break;
        }
        if (result.ok()) {
            if (request.onProgress) request.onProgress(offset, offset);
            break;
        }
        if (result.status && result.status != 416) {
            result = failed(std::move(result), ErrorKind::Protocol,
                            "The server answered: " + std::to_string(result.status) + " " + result.reason);
            break;
        }
        const bool broken = wrongRange || result.status == 416 || result.kind == ErrorKind::Truncated ||
                            result.kind == ErrorKind::Network || result.kind == ErrorKind::Timeout;
        // Without any progress another attempt is pointless.
        const bool again = broken && attempt < kAttempts && (!deadline || nowMs() < deadline) &&
                           (offset > before || resumeAt);
        if (!again) {
            if (result.kind == ErrorKind::None || wrongRange)
                result = failed(std::move(result), ErrorKind::Protocol, "The server sent the wrong part of the file");
            break;
        }
        if (wrongRange || result.status == 416 || (offset == before && resumeAt)) validator.clear();
        if (request.onTrace) request.onTrace('*', "Interrupted after " + std::to_string(offset) + " bytes, trying again");
    }
    bool good = result.ok();
    if (good && fsync(fd) < 0 && errno != EINVAL) good = false;
    if (close(fd) < 0) good = false;
    if (good && rename(temporary.c_str(), path.c_str()) < 0) good = false;
    if (!good) {
        if (result.ok()) result = failed(std::move(result), ErrorKind::File, path + " can not be written: " + strerror(errno));
        unlink(temporary.c_str());
    }
    *response = std::move(result);
    return good;
}

bool download(const std::string& url, const std::string& path, std::string* error,
              const std::function<bool(uint64_t, uint64_t)>& onProgress) {
    Request request;
    Response response;
    request.url = url;
    request.maxBody = UINT64_MAX;
    request.onProgress = onProgress;
    bool good = download(request, path, &response);
    if (error) *error = response.error;
    return good;
}

}  // namespace http
