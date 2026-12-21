// curl: transfer a URL.  The most used options of the well-known tool, with
// the same letters, output and exit codes; everything else is refused.
#include <http/http.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#ifndef MINIOS_VERSION
#define MINIOS_VERSION "0"
#endif

namespace {

// Exit codes of curl.
enum Exit {
    OK = 0, UNSUPPORTED = 1, USAGE = 2, BAD_URL = 3, NO_HOST = 6, NO_CONNECT = 7, WEIRD_ANSWER = 8,
    PARTIAL = 18, HTTP_ERROR = 22, WRITE_ERROR = 23, READ_ERROR = 26, TIMEOUT = 28, TLS_ERROR = 35,
    TOO_MANY_REDIRECTS = 47, EMPTY_ANSWER = 52, RECEIVE_ERROR = 56, BAD_CERTIFICATE = 60,
    BAD_ENCODING = 61, TOO_LARGE = 63,
};

const char kUsage[] =
    "Usage: curl [options] URL...\n"
    "  -o FILE           write to FILE instead of the terminal\n"
    "  -O                write to a file named like the remote one\n"
    "  -L                follow redirects\n"
    "  -I                show only the headers (HEAD request)\n"
    "  -i                show the headers before the body\n"
    "  -s                silent: no progress, no error messages\n"
    "  -S                show errors even with -s\n"
    "  -f                fail (exit code 22) when the server reports an error\n"
    "  -v                show the conversation\n"
    "  -d DATA           send DATA with POST; @FILE reads it from a file\n"
    "  -H 'NAME: VALUE'  send this header; 'NAME:' removes a standard one\n"
    "  -X METHOD         request method\n"
    "  -A NAME           name of the client (User-Agent)\n"
    "  -m, --max-time SECONDS\n"
    "                    give up after this time\n"
    "  -h, --help        this text\n"
    "  -V, --version     version\n"
    "Certificates are always verified.\n";

struct Options {
    std::vector<std::string> urls, outputs;     // "" = remote name
    http::Headers headers;
    std::string method, data, agent;
    bool follow = false, headOnly = false, include = false, silent = false, showErrors = false;
    bool fail = false, verbose = false, hasData = false;
    int maxTimeMs = 0;
};

int complain(int code, const std::string& text) {
    fprintf(stderr, "curl: %s\n", text.c_str());
    return code;
}

bool readData(const char* argument, std::string* data) {
    if (argument[0] != '@') {
        *data += argument;
        return true;
    }
    int fd = strcmp(argument, "@-") ? open(argument + 1, O_RDONLY | O_CLOEXEC) : dup(0);
    if (fd < 0) return false;
    char buf[4096];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0 || (n < 0 && errno == EINTR))
        for (ssize_t i = 0; i < n; i++)         // like curl: text without line ends
            if (buf[i] != '\r' && buf[i] != '\n' && buf[i] != 0) *data += buf[i];
    close(fd);
    return n == 0;
}

// Returns -1 to go on, or an exit code.
int apply(Options* o, char option, const char* value) {
    switch (option) {
    case 'o': o->outputs.push_back(value); break;
    case 'O': o->outputs.push_back(""); break;
    case 'L': o->follow = true; break;
    case 'I': o->headOnly = true; break;
    case 'i': o->include = true; break;
    case 's': o->silent = true; break;
    case 'S': o->showErrors = true; break;
    case 'f': o->fail = true; break;
    case 'v': o->verbose = true; break;
    case 'X': o->method = value; break;
    case 'A': o->headers.emplace_back("User-Agent", value); break;
    case 'd':
        if (o->hasData) o->data += '&';
        o->hasData = true;
        if (!readData(value, &o->data)) return complain(READ_ERROR, std::string("cannot read ") + (value + 1));
        break;
    case 'H': {
        const char* colon = strchr(value, ':');
        if (!colon) return complain(USAGE, std::string("header without colon: ") + value);
        const char* text = colon + 1;
        while (*text == ' ' || *text == '\t') text++;
        o->headers.emplace_back(std::string(value, (size_t)(colon - value)), text);
        break;
    }
    case 'm': {
        char* end;
        double seconds = strtod(value, &end);
        if (end == value || *end || !(seconds >= 0 && seconds < 2000000))
            return complain(USAGE, std::string("invalid time: ") + value);
        o->maxTimeMs = seconds > 0 && seconds < 0.001 ? 1 : (int)(seconds * 1000);
        break;
    }
    case 'h': fputs(kUsage, stdout); return OK;
    case 'V': puts("curl (MiniOS) " MINIOS_VERSION "\nProtocols: http https"); return OK;
    default: return USAGE;
    }
    return -1;
}

int parse(int argc, char** argv, Options* o) {
    static const struct {
        const char* name;
        char letter;
    } longNames[] = {
        {"output", 'o'}, {"remote-name", 'O'}, {"location", 'L'}, {"head", 'I'}, {"include", 'i'},
        {"silent", 's'}, {"show-error", 'S'}, {"fail", 'f'}, {"verbose", 'v'}, {"data", 'd'},
        {"header", 'H'}, {"request", 'X'}, {"user-agent", 'A'}, {"max-time", 'm'}, {"help", 'h'},
        {"version", 'V'}};
    static const char all[] = "oOLIisSfvdHXAmhV", withValue[] = "odHXAm";
    bool optionsEnd = false;
    for (int i = 1; i < argc; i++) {
        const char* text = argv[i];
        if (optionsEnd || text[0] != '-' || !text[1]) {
            o->urls.push_back(text);
            continue;
        }
        if (!strcmp(text, "--")) {
            optionsEnd = true;
            continue;
        }
        if (text[1] == '-') {
            char letter = 0;
            for (const auto& known : longNames)
                if (!strcmp(text + 2, known.name)) letter = known.letter;
            if (!letter) return complain(USAGE, std::string("option ") + text + ": is unknown (try curl --help)");
            const char* value = nullptr;
            if (strchr(withValue, letter) && !(value = argv[++i]))
                return complain(USAGE, std::string("option ") + text + ": requires a value");
            int code = apply(o, letter, value);
            if (code >= 0) return code;
            continue;
        }
        // "-sSfL", "-ofile", "-o file"
        for (const char* p = text + 1; *p; p++) {
            const std::string name = std::string("option -") + *p;
            if (!strchr(all, *p)) return complain(USAGE, name + ": is unknown (try curl --help)");
            const char* value = nullptr;
            const bool wants = strchr(withValue, *p) != nullptr;
            if (wants && !(value = p[1] ? p + 1 : argv[++i])) return complain(USAGE, name + ": requires a value");
            int code = apply(o, *p, value);
            if (code >= 0) return code;
            if (wants) break;
        }
    }
    if (o->urls.empty()) return complain(USAGE, "no URL given (try curl --help)");
    if (o->headOnly && o->hasData) return complain(USAGE, "-I and -d can not be combined");
    return -1;
}

int exitCode(http::ErrorKind kind, bool anything) {
    switch (kind) {
    case http::ErrorKind::None: return OK;
    case http::ErrorKind::Url: return BAD_URL;
    case http::ErrorKind::Unsupported: return UNSUPPORTED;
    case http::ErrorKind::Resolve: return NO_HOST;
    case http::ErrorKind::Connect: return NO_CONNECT;
    case http::ErrorKind::Timeout: return TIMEOUT;
    case http::ErrorKind::Certificate: return BAD_CERTIFICATE;
    case http::ErrorKind::Tls: return TLS_ERROR;
    case http::ErrorKind::Network: return anything ? RECEIVE_ERROR : EMPTY_ANSWER;
    case http::ErrorKind::Protocol: return WEIRD_ANSWER;
    case http::ErrorKind::Truncated: return PARTIAL;
    case http::ErrorKind::Encoding: return BAD_ENCODING;
    case http::ErrorKind::TooLarge: return TOO_LARGE;
    case http::ErrorKind::Redirect: return TOO_MANY_REDIRECTS;
    case http::ErrorKind::Cancelled:
    case http::ErrorKind::File: return WRITE_ERROR;
    }
    return RECEIVE_ERROR;
}

double seconds() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
std::string amount(double bytes) {
    static const char* const units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    int unit = 0;
    while (bytes >= 1024 && unit < 4) bytes /= 1024, unit++;
    char text[32];
    snprintf(text, sizeof(text), unit ? "%.1f %s" : "%.0f %s", bytes, units[unit]);
    return text;
}

class Transfer {
public:
    Transfer(const Options& options, const std::string& file, bool toFile)
        : o_(options), file_(file), toFile_(toFile), start_(seconds()) {}
    ~Transfer() {
        if (fd_ > 2) close(fd_);
    }

    int run(const std::string& url) {
        http::Request request;
        request.url = url;
        request.headers = o_.headers;
        request.method = !o_.method.empty() ? o_.method : o_.headOnly ? "HEAD" : o_.hasData ? "POST" : "GET";
        request.body = o_.data;
        request.maxRedirects = o_.follow ? 50 : 0;
        request.maxBody = UINT64_MAX;
        request.totalMs = o_.maxTimeMs;
        // Like curl: no compression unless asked for, and then it stays.
        if (!has("Accept-Encoding")) request.headers.emplace_back("Accept-Encoding", "");
        if (o_.hasData && !has("Content-Type"))
            request.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
        request.onData = [this](const void* data, size_t size) { return put(data, size); };
        request.onTrace = [this](char kind, std::string_view line) { trace(kind, line); };
        if (toFile_ && !o_.silent)
            request.onProgress = [this](uint64_t done, uint64_t total) { return progress(done, total, false); };

        http::Response r = http::fetch(request);
        const bool rejected = o_.fail && r.status >= 400;
        if (!rejected && !r.body.empty()) put(r.body.data(), r.body.size());
        if (r.status && !rejected && !broken_) open();          // an empty body is a file, too
        if (fd_ > 2) {
            if (close(fd_) < 0) broken_ = errno;
            fd_ = -1;
        }
        if (shown_) progress(lastDone_, lastTotal_, true);
        if (broken_) return report(WRITE_ERROR, "cannot write " + (toFile_ ? file_ : "the output") + ": " + strerror(broken_));
        if (rejected)
            return report(HTTP_ERROR, "The requested URL returned error: " + std::to_string(r.status) + " " + r.reason);
        if (!r.status) return report(exitCode(r.kind, answered_), r.error);
        return OK;
    }

private:
    bool has(const char* name) const {
        for (const auto& h : o_.headers)
            if (!strcasecmp(h.first.c_str(), name)) return true;
        return false;
    }
    int report(int code, const std::string& text) const {
        if (!o_.silent || o_.showErrors) fprintf(stderr, "curl: (%d) %s\n", code, text.c_str());
        return code;
    }
    bool open() {
        if (fd_ >= 0) return true;
        fd_ = toFile_ ? ::open(file_.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : 1;
        if (fd_ < 0) broken_ = errno;
        return fd_ >= 0;
    }
    bool put(const void* data, size_t size) {
        if (broken_ || !open()) return false;
        const char* p = (const char*)data;
        while (size) {
            ssize_t n = write(fd_, p, size);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                broken_ = n < 0 ? errno : ENOSPC;
                return false;
            }
            p += n;
            size -= (size_t)n;
        }
        return true;
    }
    void trace(char kind, std::string_view line) {
        if (kind == '<') {
            answered_ = true;
            if (o_.headOnly || o_.include) {
                put(line.data(), line.size());
                put("\r\n", 2);
            }
        }
        if (o_.verbose) fprintf(stderr, "%c %.*s\n", kind, (int)line.size(), line.data());
    }
    bool progress(uint64_t done, uint64_t total, bool last) {
        lastDone_ = done;
        lastTotal_ = total;
        const double now = seconds(), elapsed = now - start_;
        if (!last && now - shownAt_ < 0.25) return true;
        shownAt_ = now;
        shown_ = true;
        std::string line = file_ + "  " + amount((double)done);
        if (total) {
            char percent[16];
            snprintf(percent, sizeof(percent), "%3d%%  ", (int)(100.0 * (double)done / (double)total));
            line = percent + line + " of " + amount((double)total);
        }
        if (elapsed > 0.05) line += "  " + amount((double)done / elapsed) + "/s";
        fprintf(stderr, "\r%s\x1b[K%s", line.c_str(), last ? "\n" : "");
        fflush(stderr);
        return true;
    }

    const Options& o_;
    const std::string file_;
    const bool toFile_;
    int fd_ = -1, broken_ = 0;
    bool answered_ = false, shown_ = false;
    double start_, shownAt_ = 0;
    uint64_t lastDone_ = 0, lastTotal_ = 0;
};

// The last part of the path; it must not lead out of the current directory.
std::string remoteName(const std::string& url) {
    http::Url parsed;
    if (!http::Url::parse(url, &parsed)) return "";
    std::string name = parsed.path.substr(parsed.path.rfind('/') + 1);
    return name == "." || name == ".." ? "" : name;
}

}  // namespace

int main(int argc, char** argv) {
    Options options;
    int code = parse(argc, argv, &options);
    if (code >= 0) return code;
    code = OK;
    for (size_t i = 0; i < options.urls.size(); i++) {
        std::string url = options.urls[i], file;
        if (url.find("://") == std::string::npos) url = "http://" + url;
        bool toFile = i < options.outputs.size();
        if (toFile) {
            file = options.outputs[i].empty() ? remoteName(url) : options.outputs[i];
            if (file.empty()) return complain(WRITE_ERROR, "the URL contains no file name, use -o");
            if (file == "-") toFile = false;
        }
        code = Transfer(options, file, toFile).run(url);
    }
    return code;
}
