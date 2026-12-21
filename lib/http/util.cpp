#include "internal.h"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <poll.h>

namespace http::detail {

std::string lowerCase(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = lower(c);
    return out;
}
bool equalNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}
std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    return text;
}
// The part before the separator; *rest becomes the part behind it, with
// data() == nullptr after the last one.
std::string_view cut(std::string_view* rest, char separator) {
    size_t at = rest->find(separator);
    std::string_view part = rest->substr(0, at);
    *rest = at == std::string_view::npos ? std::string_view() : rest->substr(at + 1);
    return part;
}
bool isToken(std::string_view text) {
    for (char c : text)
        if (!isAlpha(c) && !isDigit(c) && (c == 0 || !strchr("!#$%&'*+-.^_`|~", c))) return false;
    return !text.empty();
}
bool parseNumber(std::string_view text, uint64_t* out) {
    uint64_t value = 0;
    for (char c : text) {
        if (!isDigit(c) || value > (UINT64_MAX - 9) / 10) return false;
        value = value * 10 + (uint64_t)(c - '0');
    }
    *out = value;
    return !text.empty();
}
const std::string* findHeader(const Headers& headers, std::string_view name) {
    for (const auto& h : headers)
        if (equalNoCase(h.first, name)) return &h.second;
    return nullptr;
}
bool isIpAddress(std::string_view host) {
    if (host.starts_with("[")) return true;
    // Url only lets proper addresses pass with a numeric last label.
    size_t dot = host.rfind('.');
    uint64_t value;
    return dot != std::string_view::npos && parseNumber(host.substr(dot + 1), &value);
}

int64_t nowMs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
bool Control::keepGoing() {
    if (deadline && nowMs() >= deadline) {
        errno = ETIMEDOUT;
        return false;
    }
    if (progress && *progress && !(*progress)(done, total)) {
        errno = ECANCELED;
        return false;
    }
    return true;
}
int waitFor(int fd, short events, int timeoutMs, Control* control) {
    const int64_t end = nowMs() + timeoutMs;
    for (;;) {
        pollfd p = {fd, events, 0};
        int64_t left = end - nowMs();
        if (left <= 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        int n = poll(&p, 1, left > 200 ? 200 : (int)left);
        if (n > 0) return 0;
        if (n < 0 && errno != EINTR) return -1;
        if (!control->keepGoing()) return -1;
    }
}

bool Failure::set(ErrorKind k, std::string t) {
    kind = k;
    text = std::move(t);
    return false;
}
bool Failure::fromErrno(const std::string& host, const char* what) {
    switch (errno) {
    case ETIMEDOUT: return set(ErrorKind::Timeout, host + " took too long (" + what + ")");
    case ECANCELED: return set(ErrorKind::Cancelled, "Cancelled");
    case EACCES:
    case EPROTO: return set(ErrorKind::Tls, "The encrypted connection to " + host + " was damaged");
    default:
        return set(ErrorKind::Network, "The connection to " + host + " broke (" + what + "): " +
                   strerror(errno));
    }
}

ssize_t Reader::fill() {
    ssize_t n = stream_->read(buf_, sizeof(buf_));
    pos_ = 0;
    end_ = n > 0 ? (size_t)n : 0;
    if (n > 0) received_ += (uint64_t)n;
    return n;
}
int Reader::line(std::string* out, size_t limit) {
    out->clear();
    for (;;) {
        if (pos_ == end_) {
            ssize_t n = fill();
            if (n <= 0) return (int)n;
        }
        const char* start = buf_ + pos_;
        const char* eol = (const char*)memchr(start, '\n', end_ - pos_);
        size_t n = eol ? (size_t)(eol - start) : end_ - pos_;
        if (out->size() + n > limit) {
            errno = EMSGSIZE;
            return -1;
        }
        out->append(start, n);
        pos_ += n + (eol != nullptr);
        if (eol) {
            if (!out->empty() && out->back() == '\r') out->pop_back();
            return 1;
        }
    }
}
ssize_t Reader::read(void* buf, size_t size) {
    if (pos_ == end_) {
        // Large reads go directly to the caller.
        if (size >= sizeof(buf_)) {
            ssize_t n = stream_->read(buf, size);
            if (n > 0) received_ += (uint64_t)n;
            return n;
        }
        ssize_t n = fill();
        if (n <= 0) return n;
    }
    if (size > end_ - pos_) size = end_ - pos_;
    memcpy(buf, buf_ + pos_, size);
    pos_ += size;
    return (ssize_t)size;
}

}  // namespace http::detail
