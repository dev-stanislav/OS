// The cookie jar (RFC 6265).
#include "internal.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

namespace http::detail {
namespace {

constexpr size_t kMaxCookie = 4096, kMaxPerDomain = 100, kMaxCookies = 2000;
constexpr off_t kMaxFile = 8 << 20;
constexpr int64_t kNever = 0;

struct Cookie {
    std::string name, value, domain, path;
    int64_t expires = kNever;           // 0 = until the program ends
    uint64_t order = 0;
    bool hostOnly = true, secure = false, httpOnly = false;
};
struct Jar {
    std::vector<Cookie> cookies;
    std::string file;
    uint64_t counter = 0;
    bool dirty = false;
    int64_t saved = -1000000;
};
pthread_mutex_t jarLock = PTHREAD_MUTEX_INITIALIZER;
Jar& jar() {
    static Jar* one = new Jar;          // see pool()
    return *one;
}
struct Locked {
    Locked() { pthread_mutex_lock(&jarLock); }
    ~Locked() { pthread_mutex_unlock(&jarLock); }
};

bool domainMatches(std::string_view host, std::string_view domain) {
    return host == domain || (host.size() > domain.size() && host.ends_with(domain) &&
                              host[host.size() - domain.size() - 1] == '.' && !isIpAddress(host));
}
bool pathMatches(std::string_view path, std::string_view prefix) {
    return path.starts_with(prefix) &&
           (path.size() == prefix.size() || prefix.ends_with("/") || path[prefix.size()] == '/');
}
bool clean(std::string_view text) {
    for (char c : text)
        if ((unsigned char)c < 0x20 || c == 0x7f) return false;
    return true;
}

void save(Jar& j) {
    j.dirty = false;
    j.saved = nowMs();
    if (j.file.empty()) return;
    std::string text = "# MiniOS cookies: domain, host only, path, secure, http only, expires, name, value\n";
    const int64_t now = time(nullptr);
    for (const Cookie& c : j.cookies) {
        if (c.expires <= now) continue;         // session cookies are not kept
        char numbers[64];
        text += c.domain + "\t" + (c.hostOnly ? "1" : "0") + "\t" + c.path;
        snprintf(numbers, sizeof(numbers), "\t%d\t%d\t%lld\t", c.secure, c.httpOnly, (long long)c.expires);
        text += numbers + c.name + "\t" + c.value + "\n";
    }
    // Only the user may read it: cookies are as good as passwords.
    const std::string temporary = j.file + ".new";
    int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    size_t done = 0;
    while (done < text.size()) {
        ssize_t n = write(fd, text.data() + done, text.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += (size_t)n;
    }
    bool good = done == text.size() && fsync(fd) == 0;
    close(fd);
    if (!good || rename(temporary.c_str(), j.file.c_str()) < 0) unlink(temporary.c_str());
}
void saveAtExit() {
    Locked lock;
    if (jar().dirty) save(jar());
}
// Many answers set cookies; the file is written every few seconds at most.
void changed(Jar& j) {
    static bool registered = false;
    if (!registered) registered = atexit(saveAtExit) == 0;
    j.dirty = true;
    if (nowMs() - j.saved > 3000) save(j);
}

void load(Jar& j) {
    int fd = open(j.file.c_str(), O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0) return;
    std::string text;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size < kMaxFile) {
        char buf[4096];
        for (ssize_t n; (n = read(fd, buf, sizeof(buf))) > 0 && text.size() < (size_t)kMaxFile;)
            text.append(buf, (size_t)n);
    }
    close(fd);
    std::string_view rest = text;
    while (rest.data() && j.cookies.size() < kMaxCookies) {
        std::string_view line = cut(&rest, '\n'), field[8];
        if (line.empty() || line[0] == '#') continue;
        int n = 0;
        while (n < 8 && line.data()) field[n++] = cut(&line, '\t');
        uint64_t expires;
        if (n != 8 || line.data() || field[0].empty() || !field[2].starts_with("/") ||
            !parseNumber(field[5], &expires) || expires > INT64_MAX || field[6].size() + field[7].size() > kMaxCookie ||
            !clean(field[6]) || !clean(field[7]))
            continue;
        Cookie c;
        c.domain = std::string(field[0]);
        c.hostOnly = field[1] == "1";
        c.path = std::string(field[2]);
        c.secure = field[3] == "1";
        c.httpOnly = field[4] == "1";
        c.expires = (int64_t)expires;
        c.name = std::string(field[6]);
        c.value = std::string(field[7]);
        c.order = ++j.counter;
        j.cookies.push_back(std::move(c));
    }
}

int64_t daysSince1970(int64_t year, int month, int day) {
    if (month <= 2) year--, month += 12;
    return year * 365 + year / 4 - year / 100 + year / 400 + (153 * (month - 3) + 2) / 5 + day - 1 - 719468;
}

void storeOne(Jar& j, const Url& url, std::string_view header) {
    std::string_view rest = header;
    std::string_view pair = trim(cut(&rest, ';'));
    size_t equals = pair.find('=');
    if (equals == std::string_view::npos || pair.size() > kMaxCookie || !clean(header)) return;
    Cookie c;
    c.name = std::string(trim(pair.substr(0, equals)));
    c.value = std::string(trim(pair.substr(equals + 1)));
    if (c.name.empty()) return;
    c.domain = url.host;
    bool hasAge = false, hasPath = false;
    const int64_t now = time(nullptr);
    while (rest.data()) {
        std::string_view value = trim(cut(&rest, ';'));
        std::string_view name = trim(cut(&value, '='));
        value = trim(value);
        if (equalNoCase(name, "Expires") && !hasAge) {
            int64_t when;
            // 0 means "session", so a date in 1970 becomes 1: long expired.
            if (parseCookieDate(value, &when)) c.expires = when > 0 ? when : 1;
        } else if (equalNoCase(name, "Max-Age") && !value.empty()) {
            uint64_t seconds = 0;
            bool negative = value[0] == '-';
            if (!parseNumber(negative ? value.substr(1) : value, &seconds)) continue;
            hasAge = true;
            if (seconds > 400u * 86400) seconds = 400u * 86400;     // RFC 6265bis: 400 days
            c.expires = negative || seconds == 0 ? 1 : now + (int64_t)seconds;
        } else if (equalNoCase(name, "Domain")) {
            if (value.starts_with(".")) value.remove_prefix(1);
            if (value.empty()) continue;
            std::string domain = lowerCase(value);
            if (domain == url.host) {
                // On a public suffix itself the cookie stays with that host.
                c.hostOnly = isIpAddress(domain) || isPublicSuffix(domain);
            } else {
                if (!domainMatches(url.host, domain) || isPublicSuffix(domain)) return;
                c.hostOnly = false;
            }
            c.domain = domain;
        } else if (equalNoCase(name, "Path")) {
            hasPath = value.starts_with("/");
            if (hasPath) c.path = std::string(value);
        } else if (equalNoCase(name, "Secure")) {
            c.secure = true;
        } else if (equalNoCase(name, "HttpOnly")) {
            c.httpOnly = true;
        }
    }
    if (!hasPath) {
        size_t slash = url.path.rfind('/');
        c.path = slash == 0 || slash == std::string::npos ? "/" : url.path.substr(0, slash);
    }
    const bool https = url.scheme == "https";
    if (c.secure && !https) return;
    if (c.name.starts_with("__Secure-") && !c.secure) return;
    if (c.name.starts_with("__Host-") && (!c.secure || !c.hostOnly || c.path != "/")) return;

    auto& list = j.cookies;
    bool wasStored = false;
    for (size_t i = 0; i < list.size(); i++) {
        const Cookie& old = list[i];
        if (old.name != c.name) continue;
        // An unencrypted page must not replace what an encrypted one set.
        if (old.secure && !https && (domainMatches(old.domain, c.domain) || domainMatches(c.domain, old.domain)) &&
            pathMatches(c.path, old.path))
            return;
        if (old.domain == c.domain && old.path == c.path && old.hostOnly == c.hostOnly) {
            c.order = old.order;
            wasStored = old.expires != kNever;
            list.erase(list.begin() + (ptrdiff_t)i--);
        }
    }
    const bool persistent = c.expires != kNever;
    if (!persistent || c.expires > now) {
        size_t same = 0, oldest = list.size(), oldestSame = list.size();
        for (size_t i = 0; i < list.size(); i++) {
            if (oldest == list.size() || list[i].order < list[oldest].order) oldest = i;
            if (list[i].domain != c.domain) continue;
            same++;
            if (oldestSame == list.size() || list[i].order < list[oldestSame].order) oldestSame = i;
        }
        if (same >= kMaxPerDomain) list.erase(list.begin() + (ptrdiff_t)oldestSame);
        else if (list.size() >= kMaxCookies) list.erase(list.begin() + (ptrdiff_t)oldest);
        if (!c.order) c.order = ++j.counter;
        list.push_back(std::move(c));
    }
    if (persistent || wasStored) changed(j);
}

}  // namespace

// There is no complete list of public suffixes on board (it changes weekly).
// Refused are: names with one label, the usual second level below country
// codes ("co.uk"), and large hosting domains whose customers get subdomains.
bool isPublicSuffix(std::string_view domain) {
    static const char* const second[] = {
        "ac", "asn", "co", "com", "edu", "ed", "gen", "go", "gob", "gouv", "gov", "govt", "gub", "gv",
        "id", "info", "lg", "ltd", "me", "mil", "ne", "net", "nhs", "nic", "nom", "or", "org", "plc",
        "police", "re", "sch", "school", "web"};
    static const char* const hosting[] = {
        "appspot.com", "azurewebsites.net", "blogspot.com", "cloudfront.net", "fly.dev", "firebaseapp.com",
        "github.io", "gitlab.io", "herokuapp.com", "netlify.app", "neocities.org", "onrender.com",
        "pages.dev", "s3.amazonaws.com", "surge.sh", "translate.goog", "vercel.app", "web.app",
        "workers.dev", "wordpress.com", "uk.com", "us.com", "eu.org"};
    size_t dot = domain.find('.');
    if (dot == std::string_view::npos) return true;
    for (const char* name : hosting)
        if (domain == name) return true;
    std::string_view first = domain.substr(0, dot), rest = domain.substr(dot + 1);
    if (rest.size() != 2) return false;
    for (const char* name : second)
        if (first == name) return true;
    return false;
}

// RFC 6265, 5.1.1: tolerant, because servers write dates in many ways.
bool parseCookieDate(std::string_view text, int64_t* out) {
    static const char months[] = "janfebmaraprmayjunjulaugsepoctnovdec";
    int hour = -1, minute = 0, second = 0, day = -1, month = -1, year = -1;
    size_t i = 0;
    while (i < text.size()) {
        auto delimiter = [](char c) {
            return c == '\t' || (c >= 0x20 && c <= 0x2f) || (c >= 0x3b && c <= 0x40) ||
                   (c >= 0x5b && c <= 0x60) || (c >= 0x7b && c <= 0x7e);
        };
        while (i < text.size() && delimiter(text[i])) i++;
        size_t start = i;
        while (i < text.size() && !delimiter(text[i])) i++;
        std::string_view token = text.substr(start, i - start);
        if (token.empty()) break;
        size_t digits = 0;
        int number = 0;
        while (digits < token.size() && digits < 5 && isDigit(token[digits])) number = number * 10 + (token[digits++] - '0');
        if (hour < 0 && (digits == 1 || digits == 2) && digits < token.size() && token[digits] == ':') {
            int parts[3] = {0, 0, 0}, n = 0;
            for (std::string_view rest = token; n < 3 && rest.data(); n++) {
                std::string_view part = cut(&rest, ':');
                if (part.empty() || !isDigit(part[0])) return false;
                parts[n] = part[0] - '0';
                if (part.size() > 1 && isDigit(part[1])) parts[n] = parts[n] * 10 + (part[1] - '0');
            }
            if (n != 3) return false;
            hour = parts[0], minute = parts[1], second = parts[2];
        } else if (day < 0 && (digits == 1 || digits == 2)) {
            day = number;
        } else if (month < 0 && digits == 0 && token.size() >= 3) {
            for (int m = 0; m < 12; m++)
                if (equalNoCase(token.substr(0, 3), std::string_view(months + 3 * m, 3))) month = m + 1;
        } else if (year < 0 && digits >= 2 && digits <= 4) {
            year = number;
            if (digits == 2) year += year < 70 ? 2000 : 1900;
        }
    }
    if (hour < 0 || hour > 23 || minute > 59 || second > 59 || day < 1 || day > 31 || month < 0 || year < 1601)
        return false;
    *out = daysSince1970(year, month, day) * 86400 + hour * 3600 + minute * 60 + second;
    return true;
}

void storeCookies(const Url& url, const Headers& headers) {
    if (!findHeader(headers, "Set-Cookie")) return;
    Locked lock;
    for (const auto& h : headers)
        if (equalNoCase(h.first, "Set-Cookie")) storeOne(jar(), url, h.second);
}

std::string cookiesFor(const Url& url) {
    Locked lock;
    Jar& j = jar();
    const int64_t now = time(nullptr);
    std::vector<const Cookie*> found;
    std::erase_if(j.cookies, [&](const Cookie& c) { return c.expires != kNever && c.expires <= now; });
    for (const Cookie& c : j.cookies) {
        if (c.hostOnly ? url.host != c.domain : !domainMatches(url.host, c.domain)) continue;
        if (!pathMatches(url.path, c.path) || (c.secure && url.scheme != "https")) continue;
        found.push_back(&c);
    }
    // Longer paths first, then the older ones.
    std::sort(found.begin(), found.end(), [](const Cookie* a, const Cookie* b) {
        return a->path.size() != b->path.size() ? a->path.size() > b->path.size() : a->order < b->order;
    });
    std::string out;
    for (const Cookie* c : found) {
        if (out.size() + c->name.size() + c->value.size() > 16384) break;
        out += (out.empty() ? "" : "; ") + c->name + "=" + c->value;
    }
    return out;
}

}  // namespace http::detail

void http::setCookieFile(const std::string& path) {
    detail::Locked lock;
    detail::Jar& j = detail::jar();
    if (j.dirty) detail::save(j);
    j.cookies.clear();
    j.file = path;
    j.saved = -1000000;
    if (!path.empty()) detail::load(j);
}

void http::clearCookies() {
    detail::Locked lock;
    detail::Jar& j = detail::jar();
    j.cookies.clear();
    detail::save(j);
}
