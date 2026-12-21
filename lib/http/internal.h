// Shared by the files of lib/http.
#pragma once

#include <http/http.h>

#include <memory>
#include <sys/types.h>

struct tls;

namespace http::detail {

// --- small text helpers ---------------------------------------------------------
inline char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
inline bool isDigit(char c) { return c >= '0' && c <= '9'; }
inline bool isAlpha(char c) { return lower(c) >= 'a' && lower(c) <= 'z'; }
std::string lowerCase(std::string_view text);
bool equalNoCase(std::string_view a, std::string_view b);
std::string_view trim(std::string_view text);           // spaces and tabs
std::string_view cut(std::string_view* rest, char separator);
bool isToken(std::string_view text);                    // RFC 9110: method, header name
bool parseNumber(std::string_view text, uint64_t* out); // digits only, no overflow
const std::string* findHeader(const Headers& headers, std::string_view name);
bool isIpAddress(std::string_view host);

// --- time limits ------------------------------------------------------------------
int64_t nowMs();
// Decides during every wait whether to go on.
struct Control {
    int timeoutMs = 30000;
    int64_t deadline = 0;               // of the whole request, 0 = none
    uint64_t done = 0, total = 0;
    const std::function<bool(uint64_t, uint64_t)>* progress = nullptr;
    bool keepGoing();                   // false sets errno
};
// 0, or -1 and errno (ETIMEDOUT, ECANCELED).
int waitFor(int fd, short events, int timeoutMs, Control* control);

// --- connections --------------------------------------------------------------------
class Stream {
public:
    virtual ~Stream() = default;
    virtual ssize_t read(void* buf, size_t size) = 0;       // 0 = end, -1 + errno
    virtual bool write(const void* data, size_t size) = 0;  // everything
    virtual bool idle() { return false; }                   // usable for another request
    virtual void setControl(Control*) {}
    std::string cipher, subject, issuer;                    // empty without TLS
};

// Buffered input of one connection.
class Reader {
public:
    explicit Reader(Stream* stream) : stream_(stream) {}
    // Without the line end.  1 = line, 0 = end of the stream before a complete
    // line, -1 + errno; EMSGSIZE = longer than limit.
    int line(std::string* out, size_t limit);
    ssize_t read(void* buf, size_t size);
    uint64_t received() const { return received_; }
    bool empty() const { return pos_ == end_; }
private:
    ssize_t fill();
    Stream* stream_;
    char buf_[8192];
    size_t pos_ = 0, end_ = 0;
    uint64_t received_ = 0;
};

struct Failure {
    ErrorKind kind = ErrorKind::None;
    std::string text;
    bool set(ErrorKind k, std::string t);                   // returns false
    bool fromErrno(const std::string& host, const char* what);
};
using Trace = std::function<void(char, std::string_view)>;
std::unique_ptr<Stream> openConnection(const Url& url, Control* control, const Trace& trace,
                                       Failure* failure);
// Kept connections, by scheme, host and port.
std::unique_ptr<Stream> takeConnection(const Url& url);
void keepConnection(const Url& url, std::unique_ptr<Stream> stream, int seconds);

// --- messages ---------------------------------------------------------------------------
struct Head {
    int minor = 1, status = 0;
    std::string reason;
    Headers headers;
};
// `raw` sees every line.  received() of the reader tells whether anything came.
bool readHead(Reader* in, Head* head, Failure* failure, const std::string& host, const Trace& trace);

// The body of one answer without its transfer encoding.
class BodyReader {
public:
    // False: contradicting or unsupported framing.
    bool begin(Reader* in, const Head& head, bool noBody, Failure* failure);
    ssize_t read(void* buf, size_t size);                   // 0 = end, -1 = failure is set
    bool complete() const { return state_ == Done; }
    bool delimited() const { return kind_ != UntilClose; }  // connection stays usable
    uint64_t length() const { return kind_ == Length ? total_ : 0; }
    std::string host;
private:
    bool chunkHeader();
    enum { None, Length, Chunked, UntilClose } kind_ = None;
    enum { Data, ChunkStart, ChunkEnd, Done, Failed } state_ = Done;
    Reader* in_ = nullptr;
    Failure* failure_ = nullptr;
    uint64_t left_ = 0, total_ = 0;
};

// --- compression: gzip (RFC 1952), zlib (RFC 1950) and raw deflate (RFC 1951) -----------
// Streams, because downloads can be larger than the memory; gfx_inflate() of
// libgfx needs everything at once.
enum class Inflated { Ok, Damaged, SourceFailed, Stopped };
using Source = std::function<ssize_t(void* buf, size_t size)>;      // 0 = end, -1 = failed
using Sink = std::function<bool(const void* data, size_t size)>;
Inflated inflateStream(const Source& source, const Sink& sink);     // detects the format

// --- cookies --------------------------------------------------------------------------------
void storeCookies(const Url& url, const Headers& headers);
std::string cookiesFor(const Url& url);
bool isPublicSuffix(std::string_view domain);
bool parseCookieDate(std::string_view text, int64_t* out);

}  // namespace http::detail
