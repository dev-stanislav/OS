// lib/http and the curl program against local servers (httpserver.py).
#include "helper.h"
#include "internal.h"

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <string>
#include <vector>

using http::ErrorKind;
using http::Request;
using http::Response;
using http::Url;
using namespace http::detail;

int curl_main(int argc, char** argv);

// Names for the tests: *.test and localhost are this machine, "multi.test" has
// an address where nobody listens first, everything else does not exist.
extern "C" int getaddrinfo(const char* host, const char* service, const addrinfo*, addrinfo** out) {
    std::string name = host;
    std::vector<std::string> addresses;
    in_addr parsed;
    if (inet_pton(AF_INET, host, &parsed) == 1) addresses = {name};
    else if (name == "multi.test") addresses = {"127.0.0.77", "127.0.0.1"};
    else if (name == "broken.test") return EAI_AGAIN;
    else if (name == "localhost" || name.ends_with(".test")) addresses = {"127.0.0.1"};
    else return EAI_NONAME;
    *out = nullptr;
    for (size_t i = addresses.size(); i-- > 0;) {
        struct Entry {
            addrinfo info;
            sockaddr_in address;
        }* e = (Entry*)calloc(1, sizeof(Entry));
        e->address.sin_family = AF_INET;
        e->address.sin_port = htons((uint16_t)atoi(service));
        inet_pton(AF_INET, addresses[i].c_str(), &e->address.sin_addr);
        e->info.ai_family = AF_INET;
        e->info.ai_socktype = SOCK_STREAM;
        e->info.ai_addr = (sockaddr*)&e->address;
        e->info.ai_addrlen = sizeof(e->address);
        e->info.ai_next = *out;
        *out = &e->info;
    }
    return 0;
}
extern "C" void freeaddrinfo(addrinfo* list) {
    while (list) {
        addrinfo* next = list->ai_next;
        free(list);
        list = next;
    }
}

static std::string at(const std::string& server, const std::string& path, const std::string& host = "localhost") {
    return (server.starts_with("https") ? "https://" : "http://") + host + ":" + std::to_string(port_of(server.c_str())) + path;
}
static std::string slurp(const std::string& path) {
    std::string out;
    FILE* f = fopen(path.c_str(), "rb");
    char buf[4096];
    for (size_t n; f && (n = fread(buf, 1, sizeof(buf), f)) > 0;) out.append(buf, n);
    if (f) fclose(f);
    return out;
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
static std::string normal(const char* text) {
    Url url;
    return Url::parse(text, &url) ? url.str() : "(invalid)";
}
static void same(int line, const std::string& got, const std::string& want) {
    checks++;
    if (got == want) return;
    failures++;
    printf("%s:%d: FAILED: got \"%.300s\", want \"%.300s\"\n", __FILE__, line, got.c_str(), want.c_str());
}
#define SAME(got, want) same(__LINE__, got, want)

static void test_url() {
    // RFC 3986, 5.4
    static const char* const vectors[][2] = {
        {"g:h", "g:h"}, {"g", "http://a/b/c/g"}, {"./g", "http://a/b/c/g"}, {"g/", "http://a/b/c/g/"},
        {"/g", "http://a/g"}, {"//g", "http://g/"}, {"?y", "http://a/b/c/d;p?y"}, {"g?y", "http://a/b/c/g?y"},
        {"#s", "http://a/b/c/d;p?q#s"}, {"g#s", "http://a/b/c/g#s"}, {"g?y#s", "http://a/b/c/g?y#s"},
        {";x", "http://a/b/c/;x"}, {"g;x", "http://a/b/c/g;x"}, {"g;x?y#s", "http://a/b/c/g;x?y#s"},
        {"", "http://a/b/c/d;p?q"}, {".", "http://a/b/c/"}, {"./", "http://a/b/c/"}, {"..", "http://a/b/"},
        {"../", "http://a/b/"}, {"../g", "http://a/b/g"}, {"../..", "http://a/"}, {"../../", "http://a/"},
        {"../../g", "http://a/g"}, {"../../../g", "http://a/g"}, {"../../../../g", "http://a/g"},
        {"/./g", "http://a/g"}, {"/../g", "http://a/g"}, {"g.", "http://a/b/c/g."}, {".g", "http://a/b/c/.g"},
        {"g..", "http://a/b/c/g.."}, {"..g", "http://a/b/c/..g"}, {"./../g", "http://a/b/g"},
        {"./g/.", "http://a/b/c/g/"}, {"g/./h", "http://a/b/c/g/h"}, {"g/../h", "http://a/b/c/h"},
        {"g;x=1/./y", "http://a/b/c/g;x=1/y"}, {"g;x=1/../y", "http://a/b/c/y"},
        {"g?y/./x", "http://a/b/c/g?y/./x"}, {"g?y/../x", "http://a/b/c/g?y/../x"},
        {"g#s/./x", "http://a/b/c/g#s/./x"}, {"g#s/../x", "http://a/b/c/g#s/../x"},
        {"http:g", "http://a/b/c/g"}};     // the tolerant variant of the RFC
    Url base, url;
    CHECK(Url::parse("http://a/b/c/d;p?q", &base));
    for (const auto& v : vectors) SAME(base.resolve(v[0]).str(), v[1]);
    SAME(base.resolve("?").str(), "http://a/b/c/d;p");
    CHECK(base.resolve("http://").scheme.empty() && base.resolve("//a b/").scheme.empty());
    CHECK(Url::parse("mailto:me@x.org", &url) && url.host.empty() && url.path == "me@x.org");
    CHECK(url.resolve("page").scheme.empty());
    CHECK(Url::parse("file:///a/b", &url) && url.str() == "file:///a/b" && url.resolve("c").str() == "file:///a/c");

    SAME(normal("HTTP://ExAmPle.ORG:80/a/../b?x#y"), "http://example.org/b?x#y");
    SAME(normal("https://example.org:443"), "https://example.org/");
    SAME(normal("https://example.org:8443/"), "https://example.org:8443/");
    SAME(normal("http://example.org:/x"), "http://example.org/x");
    SAME(normal("  http://example.org/a b\"<>\xc3\xa9?q r#f g \n"), "http://example.org/a%20b%22%3C%3E%C3%A9?q%20r#f%20g");
    SAME(normal("http://example.org/a\nb"), "http://example.org/ab");
    SAME(normal("http:\\\\example.org\\x?a\\b"), "http://example.org/x?a\\b");
    SAME(normal("http://user:secret@example.org/"), "http://example.org/");
    SAME(normal("http://good.org@evil.org/"), "http://evil.org/");
    SAME(normal("http://example.org?x=1"), "http://example.org/?x=1");
    SAME(normal("http://[::1]:8080/"), "http://[::1]:8080/");
    SAME(normal("http://ex%61mple.org/"), "http://example.org/");
    SAME(normal("http://example.org./"), "http://example.org./");
    CHECK(Url::parse("https://a.b/c?d=e#f", &url) && url.scheme == "https" && url.host == "a.b" &&
          url.path == "/c" && url.query == "d=e" && url.fragment == "f" && url.effectivePort() == 443);
    SAME(url.str(false), "https://a.b/c?d=e");
    for (const char* bad : {"", "x", "/x", "http:", "http://", "http:///x", "http://:80/", "http://a:b/", "http://a:99999/",
                            "http://a:0/", "http://a b/", "http://a%00b/", "http://a%2fb/", "http://a..b/", "http://.a/",
                            "http://1.2.3/", "http://1.2.3.256/", "http://0x7f.1/", "http://2130706433/", "http://01.2.3.4/",
                            "http://[::1/", "http://[x]/", "http://\xff/", "http://a\xcc\x81.org/", "http://a%/", "http://a<b/"})
        SAME(normal(bad), "(invalid)");
    CHECK(normal(("http://" + std::string(64, 'a') + ".org/").c_str()) == "(invalid)");

    // RFC 3492, 7.1 and names in use
    SAME(normal("http://b\xc3\xbc" "cher.example/"), "http://xn--bcher-kva.example/");
    SAME(normal("http://B\xc3\x9c" "CHER.example/"), "http://xn--bcher-kva.example/");
    SAME(normal("http://m\xc3\xbcnchen.de/"), "http://xn--mnchen-3ya.de/");
    SAME(normal("http://\xe4\xbb\x96\xe4\xbb\xac\xe4\xb8\xba\xe4\xbb\x80\xe4\xb9\x88\xe4\xb8\x8d\xe8\xaf\xb4\xe4\xb8\xad\xe6\x96\x87/"),
         "http://xn--ihqwcrb4cv8a8dqg056pqjye/");
    SAME(normal("http://\xd0\xbf\xd0\xbe\xd1\x87\xd0\xb5\xd0\xbc\xd1\x83\xd0\xb6\xd0\xb5\xd0\xbe\xd0\xbd\xd0\xb8\xd0\xbd\xd0\xb5"
                "\xd0\xb3\xd0\xbe\xd0\xb2\xd0\xbe\xd1\x80\xd1\x8f\xd1\x82\xd0\xbf\xd0\xbe\xd1\x80\xd1\x83\xd1\x81\xd1\x81\xd0\xba\xd0\xb8/"),
         "http://xn--b1abfaaepdrnnbgefbadotcwatmq2g4l/");
    SAME(normal("http://\xd0\x9f\xd0\xa0\xd0\x95\xd0\x97\xd0\x98\xd0\x94\xd0\x95\xd0\x9d\xd0\xa2.\xd1\x80\xd1\x84/"),
         "http://xn--d1abbgf6aiiy.xn--p1ai/");
    SAME(normal("http://\xe4\xbe\x8b\xe3\x81\x88.\xe3\x83\x86\xe3\x82\xb9\xe3\x83\x88/"), "http://xn--r8jz45g.xn--zckzah/");
    SAME(normal("http://\xef\xbd\x85xample\xe3\x80\x82org/"), "http://example.org/");

    // Random text never breaks anything, and the normal form is stable.
    srand(1);
    static const char letters[] = "htp:/@.?#%[]\\ a0x-_\xc3\xbc\xe3\x80\x82\n~";
    for (int i = 0; i < 100000; i++) {
        std::string text = i % 2 ? "http://" : "";
        for (int n = rand() % 24; n > 0; n--) text += letters[(size_t)rand() % (sizeof(letters) - 1)];
        Url again;
        if (Url::parse(text, &url) && (!Url::parse(url.str(), &again) || again.str() != url.str())) {
            printf("unstable: %s -> %s\n", text.c_str(), url.str().c_str());
            CHECK(false);
            break;
        }
        base.resolve(text);
    }
}

static void test_basics() {
    Response r = http::get(at("http", "/hello"));
    CHECK(r.ok() && r.status == 200 && r.reason == "OK" && r.body == "Hello, world!\n" && !r.secure);
    CHECK(r.contentType() == "text/plain" && r.charset() == "utf-8" && r.header("content-LENGTH") == "14");
    r = http::get(at("http", "/status/404"));
    CHECK(r.status == 404 && !r.ok() && r.body == "status page" && r.error.empty());
    CHECK(http::get(at("http", "/status/204")).status == 204);

    Request q;
    q.url = at("http", "/echo?a=b c#frag");
    q.headers = {{"X-One", "1"}, {"Accept", "text/html"}, {"User-Agent", ""}, {"Content-Length", "77"}};
    r = http::fetch(q);
    CHECK(r.body.starts_with("GET /echo?a=b%20c\n") && has(r.body, "X-One: 1\n") && has(r.body, "Accept: text/html\n"));
    CHECK(!has(r.body, "User-Agent") && !has(r.body, "*/*") && !has(r.body, "Content-Length") && has(r.body, "gzip, deflate"));
    CHECK(has(r.body, "Host: localhost:" + std::to_string(port_of("http"))) && r.url == at("http", "/echo?a=b%20c#frag"));
    q = Request();
    q.url = at("http", "/echo");
    q.method = "POST";
    q.body = std::string("binary\0data", 11);
    r = http::fetch(q);
    CHECK(r.body.starts_with("POST ") && has(r.body, "Content-Length: 11\n") && r.body.ends_with(q.body));
    q.body = std::string(3000000, 'x');
    CHECK(http::fetch(q).body.ends_with(q.body));
    q.body.clear();
    CHECK(has(http::fetch(q).body, "Content-Length: 0\n"));
    q.method = "HEAD";
    q.url = at("http", "/hello");
    r = http::fetch(q);
    CHECK(r.ok() && r.body.empty() && r.header("Content-Length") == "14");

    // Requests that must not be sent at all.
    for (const char* bad : {"", "GET /x", "G\r\n", "CONNECT"}) {
        q.method = bad;
        CHECK(http::fetch(q).kind == ErrorKind::Url);
    }
    q.method = "GET";
    q.headers = {{"X", "a\r\nEvil: 1"}};
    CHECK(http::fetch(q).kind == ErrorKind::Url);
    q.headers = {{"X Y", "a"}};
    CHECK(http::fetch(q).kind == ErrorKind::Url);
    CHECK(http::get("ftp://localhost/").kind == ErrorKind::Unsupported);
    CHECK(http::get("nonsense").kind == ErrorKind::Url);
    CHECK(http::get("http://nowhere.example/").kind == ErrorKind::Resolve);
    CHECK(http::get("http://broken.test/").kind == ErrorKind::Resolve);
    r = http::get(at("closed", "/"));
    CHECK(r.status == 0 && r.kind == ErrorKind::Connect && has(r.error, "No connection to localhost port"));
    CHECK(http::get(at("http", "/hello", "multi.test")).ok());         // the second address works
    // The answer to a request that the server does not want to read.
    q = Request();
    q.url = at("http", "/early");
    q.method = "POST";
    q.body = std::string(20000000, 'x');
    r = http::fetch(q);
    CHECK(r.status == 413 || r.kind == ErrorKind::Network);
}

static void test_callbacks() {
    Request q;
    std::string data, trace;
    uint64_t last = 0, whole = 0;
    int answers = 0;
    const std::string text = slurp(std::string(test_dir) + "/text");
    q.url = at("http", "/to?url=/text");
    q.onData = [&](const void* p, size_t n) { data.append((const char*)p, n); return true; };
    q.onProgress = [&](uint64_t done, uint64_t total) { last = done, whole = total; return true; };
    q.onHeaders = [&](const Response& r) { answers++; return r.status == 302 || r.status == 200; };
    q.onTrace = [&](char kind, std::string_view line) { trace += std::string(1, kind) + " " + std::string(line) + "\n"; };
    Response r = http::fetch(q);
    CHECK(r.ok() && data == text && r.body.empty() && answers == 2 && last == text.size() && whole == text.size());
    CHECK(has(trace, "> GET /text HTTP/1.1\n") && has(trace, "< HTTP/1.1 302 Found\n") && has(trace, "* Redirected to "));
    q.onHeaders = nullptr;
    q.url = at("http", "/status/500");
    data.clear();
    r = http::fetch(q);
    CHECK(r.status == 500 && data.empty() && r.body == "status page");
    q.url = at("http", "/text");
    q.onData = [&](const void*, size_t) { return false; };
    r = http::fetch(q);
    CHECK(r.status == 0 && r.kind == ErrorKind::Cancelled);
    q.onData = nullptr;
    q.onHeaders = [](const Response&) { return false; };
    CHECK(http::fetch(q).kind == ErrorKind::Cancelled);
    q.onHeaders = nullptr;
    q.maxBody = 1000;
    r = http::fetch(q);
    CHECK(r.kind == ErrorKind::TooLarge && r.body.empty());
    q.url = at("http", "/chunked");
    r = http::fetch(q);
    CHECK(r.kind == ErrorKind::TooLarge && r.body.size() <= 1000);
}

static void test_redirects() {
    Request q;
    Response r = http::get(at("http", "/redirect/302/3"));
    CHECK(r.ok() && r.body.starts_with("GET /echo") && r.url == at("http", "/echo"));
    r = http::get(at("http", "/redirect/301/8"));
    CHECK(r.ok());
    r = http::get(at("http", "/redirect/301/9"));
    CHECK(r.status == 0 && r.kind == ErrorKind::Redirect && has(r.error, "Too many redirects"));
    q.url = at("http", "/redirect/302/1");
    q.maxRedirects = 0;
    r = http::fetch(q);
    CHECK(r.status == 302 && r.body == "moved" && r.header("location") == "../../echo");
    // Method rules
    q.maxRedirects = 5;
    q.method = "POST";
    q.body = "payload";
    q.headers = {{"Content-Type", "text/x-test"}};
    for (int code : {301, 302, 303}) {
        q.url = at("http", "/redirect/" + std::to_string(code) + "/1");
        r = http::fetch(q);
        CHECK(r.body.starts_with("GET ") && !has(r.body, "payload") && !has(r.body, "x-test") && !has(r.body, "Content-Length"));
    }
    for (int code : {307, 308}) {
        q.url = at("http", "/redirect/" + std::to_string(code) + "/2");
        r = http::fetch(q);
        CHECK(r.body.starts_with("POST ") && r.body.ends_with("payload") && has(r.body, "text/x-test"));
    }
    q.method = "PUT";
    q.url = at("http", "/redirect/302/1");
    CHECK(http::fetch(q).body.starts_with("PUT "));
    q.method = "HEAD";
    q.body.clear();
    q.url = at("http", "/redirect/303/1");
    CHECK(http::fetch(q).ok());
    // Secrets stay with the server they were meant for, even on the way back.
    q = Request();
    q.headers = {{"Authorization", "Basic c2VjcmV0"}, {"Cookie", "own=1"}, {"X-Other", "2"}};
    q.url = at("http", "/to?url=/echo");
    r = http::fetch(q);
    CHECK(has(r.body, "c2VjcmV0") && has(r.body, "own=1"));
    q.url = at("http", "/to?url=" + at("http", "/echo", "other.test"));
    r = http::fetch(q);
    CHECK(r.ok() && !has(r.body, "c2VjcmV0") && !has(r.body, "own=1") && has(r.body, "X-Other: 2") && has(r.body, "Host: other.test"));
    // To https and never back
    r = http::get(at("http", "/to?url=" + at("https", "/hello")));
    CHECK(r.ok() && r.secure && r.body == "Hello, world!\n");
    r = http::get(at("https", "/to?url=" + at("http", "/hello")));
    CHECK(r.status == 0 && r.kind == ErrorKind::Redirect && has(r.error, "unencrypted"));
    CHECK(http::get(at("raw", "/location-ftp")).kind == ErrorKind::Unsupported);
    CHECK(http::get(at("raw", "/location-bad")).kind == ErrorKind::Redirect);
    CHECK(http::get(at("raw", "/no-location")).status == 302);
    r = http::get(at("http", "/to?url=/hello%23new#old"));
    CHECK(r.url.ends_with("/hello#new"));
    CHECK(http::get(at("http", "/to?url=/hello#old")).url.ends_with("/hello#old"));
}

static void test_compression() {
    const std::string text = slurp(std::string(test_dir) + "/text");
    for (const char* name : {"gzip", "zlib", "deflate", "two", "fixed", "stored", "chunked"}) {
        Response r = http::get(at("http", std::string("/") + name));
        CHECK(r.ok() && r.body == text);
        if (r.body != text) printf("  %s: %s, %zu bytes\n", name, r.error.c_str(), r.body.size());
    }
    CHECK(http::get(at("http", "/bad")).kind == ErrorKind::Encoding);
    CHECK(http::get(at("http", "/short")).kind == ErrorKind::Encoding);
    CHECK(http::get(at("http", "/br")).kind == ErrorKind::Encoding);
    Request q;
    q.url = at("http", "/bomb");
    q.maxBody = 1000000;
    CHECK(http::fetch(q).kind == ErrorKind::TooLarge);
    q.maxBody = 3000000;
    CHECK(http::fetch(q).body == std::string(3000000, '\0'));
    // Asked for by the caller: delivered as it is.
    std::vector<std::string> samples;
    for (const char* name : {"gzip", "zlib", "deflate", "fixed", "stored"}) {
        q.url = at("http", std::string("/") + name);
        q.headers = {{"Accept-Encoding", "gzip"}};
        Response r = http::fetch(q);
        CHECK(r.ok() && r.body != text);
        samples.push_back(r.body);
    }
    // Damaged data: an error or something, but no crash and no endless loop.
    srand(4);
    size_t damaged = 0;
    for (int round = 0; round < 3000; round++) {
        std::string data = samples[(size_t)round % samples.size()];
        for (int i = rand() % 4; i >= 0; i--) data[(size_t)rand() % (round % 3 ? 200 : data.size())] = (char)rand();
        if (round % 7 == 0) data.resize((size_t)rand() % data.size());
        size_t pos = 0, size = 0;
        Source source = [&](void* buf, size_t n) {
            size_t part = 1 + (size_t)rand() % 3000;
            if (part > n) part = n;
            if (part > data.size() - pos) part = data.size() - pos;
            memcpy(buf, data.data() + pos, part);
            pos += part;
            return (ssize_t)part;
        };
        Inflated result = inflateStream(source, [&](const void*, size_t n) { return (size += n) < 2000000; });
        damaged += result != Inflated::Ok;
    }
    CHECK(damaged > 2000);
}

static void test_malformed() {
    static const struct {
        const char* name;
        ErrorKind kind;
        const char* body;
    } cases[] = {
        {"empty", ErrorKind::Network, ""}, {"garbage", ErrorKind::Protocol, ""}, {"ssh", ErrorKind::Protocol, ""},
        {"status", ErrorKind::Protocol, ""}, {"status-low", ErrorKind::Protocol, ""}, {"http2", ErrorKind::Protocol, ""},
        {"short-head", ErrorKind::Network, ""}, {"name", ErrorKind::Protocol, ""}, {"no-colon", ErrorKind::Protocol, ""},
        {"nul", ErrorKind::Protocol, ""}, {"fold-first", ErrorKind::Protocol, ""}, {"fold", ErrorKind::None, "ok"},
        {"bare-lf", ErrorKind::None, "ok"}, {"no-reason", ErrorKind::None, "ok"}, {"huge-line", ErrorKind::Protocol, ""},
        {"many", ErrorKind::Protocol, ""}, {"large-head", ErrorKind::Protocol, ""}, {"length-text", ErrorKind::Protocol, ""},
        {"length-minus", ErrorKind::Protocol, ""}, {"length-overflow", ErrorKind::Protocol, ""},
        {"length-differs", ErrorKind::Protocol, ""}, {"length-list", ErrorKind::None, "ok"},
        {"length-huge", ErrorKind::TooLarge, ""}, {"truncated", ErrorKind::Truncated, "hello"},
        {"te-gzip", ErrorKind::Protocol, ""}, {"te-both", ErrorKind::None, "ok"}, {"chunk-ext", ErrorKind::None, "ok"},
        {"chunk-size", ErrorKind::Protocol, ""}, {"chunk-empty", ErrorKind::Protocol, ""}, {"chunk-minus", ErrorKind::Protocol, ""},
        {"chunk-overflow", ErrorKind::Protocol, ""}, {"chunk-large", ErrorKind::Truncated, "ok\r\n0\r\n\r\n"},
        {"chunk-end", ErrorKind::Protocol, "ok"}, {"chunk-cut", ErrorKind::Truncated, "hel"},
        {"chunk-no-last", ErrorKind::Truncated, "ok"}, {"until-close", ErrorKind::None, "until the end"},
        {"continue", ErrorKind::None, "ok"}, {"endless-100", ErrorKind::Protocol, ""}, {"switch", ErrorKind::Protocol, ""},
        {"no-body", ErrorKind::None, ""}, {"slow-head", ErrorKind::None, "ok"}};
    for (const auto& c : cases) {
        Response r = http::get(at("raw", std::string("/") + c.name));
        checks++;
        if (r.kind != c.kind || r.body != c.body || (r.kind == ErrorKind::None) != (r.status != 0) ||
            (r.kind == ErrorKind::None) != r.error.empty()) {
            failures++;
            printf("FAILED: %s: status %d, kind %d, \"%s\", %zu bytes\n", c.name, r.status, (int)r.kind, r.error.c_str(), r.body.size());
        }
    }
    SAME(http::get(at("raw", "/fold")).header("X-Long"), "one two");
}

// The parsers alone, with mutated answers in random pieces.
class MemoryStream : public Stream {
public:
    explicit MemoryStream(std::string data) : data_(std::move(data)) {}
    ssize_t read(void* buf, size_t size) override {
        size_t n = 1 + (size_t)rand() % 40;
        if (n > size) n = size;
        if (n > data_.size() - pos_) n = data_.size() - pos_;
        memcpy(buf, data_.data() + pos_, n);
        pos_ += n;
        return (ssize_t)n;
    }
    bool write(const void*, size_t) override { return true; }
private:
    std::string data_;
    size_t pos_ = 0;
};
static void test_fuzz() {
    static const char* const seeds[] = {
        "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n1a;x=y\r\nabcdefghijklmnopqrstuvwxyz\r\n0\r\nA: b\r\n\r\n",
        "HTTP/1.1 206 Partial\r\nContent-Length: 11\r\nSet-Cookie: a=b; Path=/; Max-Age=10; Expires=Wed, 21 Oct 2099 07:28:00 GMT\r\n folded\r\n\r\nhello world",
        "HTTP/1.0 404 Not Found\r\nConnection: close\r\nContent-Length: 3, 3\r\n\r\nabc"};
    static const char interesting[] = "\r\n:;, 0-9afF\x00\xff\t=/";
    srand(5);
    Url url;
    Url::parse("http://fuzz.test/", &url);
    size_t complete = 0;
    for (int round = 0; round < 60000; round++) {
        std::string data = seeds[round % 3];
        for (int i = rand() % 5; i > 0; i--) {
            size_t p = (size_t)rand() % data.size();
            char c = rand() % 2 ? interesting[(size_t)rand() % (sizeof(interesting) - 1)] : (char)rand();
            if (rand() % 3 == 0) data.insert(p, 1 + (size_t)rand() % 3, c);
            else if (rand() % 3 == 0 && data.size() > 20) data.erase(p, 1 + (size_t)rand() % 5);
            else data[p] = c;
        }
        MemoryStream stream(data);
        Reader reader(&stream);
        Head head;
        Failure failure;
        if (!readHead(&reader, &head, &failure, "x", nullptr)) {
            CHECK(failure.kind != ErrorKind::None);
            continue;
        }
        storeCookies(url, head.headers);
        BodyReader body;
        body.host = "x";
        if (!body.begin(&reader, head, false, &failure)) continue;
        char buf[64];
        size_t total = 0;
        ssize_t n;
        while ((n = body.read(buf, 1 + (size_t)rand() % sizeof(buf))) > 0) total += (size_t)n;
        CHECK(total <= data.size() && (n == 0) == body.complete());
        complete += n == 0;
    }
    CHECK(complete > 5000);
    cookiesFor(url);
    http::clearCookies();
}

static void test_pool() {
    http::closeIdleConnections();
    const std::string first = http::get(at("http", "/peer")).body;
    CHECK(!first.empty() && http::get(at("http", "/peer")).body == first);
    CHECK(http::get(at("http", "/chunked")).ok() && http::get(at("http", "/gzip")).ok());
    http::get(at("http", "/redirect/302/3"));
    CHECK(http::get(at("http", "/peer")).body == first);
    CHECK(http::get(at("http", "/peer", "other.test")).body != first);         // other name, other connection
    http::closeIdleConnections();
    CHECK(http::get(at("http", "/peer")).body != first);
    const std::string secure = http::get(at("https", "/peer")).body;
    CHECK(!secure.empty() && http::get(at("https", "/peer")).body == secure);
    // The server closes a kept connection without a word.
    for (int i = 0; i < 20; i++) CHECK(http::get(at("http", "/drops")).body == std::to_string(i + 1));
    for (int i = 0; i < 5; i++) CHECK(http::get(at("https", "/drops")).ok());
    // Not used longer than the server wants it to be.
    http::closeIdleConnections();
    const std::string brief = http::get(at("http", "/peer?ka=timeout%3D1")).body;
    CHECK(http::get(at("http", "/peer")).body != brief);
    // The server sends a body where none is allowed: it must not become the next answer.
    for (int i = 0; i < 30; i++)
        CHECK(http::get(at("http", "/status/204")).body.empty() && http::get(at("http", "/hello")).body == "Hello, world!\n");
    // An unfinished answer spoils the connection.
    http::closeIdleConnections();
    const std::string before = http::get(at("http", "/peer")).body;
    Request q;
    q.url = at("http", "/text");
    q.onData = [](const void*, size_t) { return false; };
    http::fetch(q);
    CHECK(http::get(at("http", "/peer")).body != before);
}

static void test_https() {
    Response r = http::get(at("https", "/hello", "good.test"));
    CHECK(r.ok() && r.secure && r.cipher.starts_with("TLS 1.2, ECDHE-"));
    CHECK(r.certificateSubject == "CN=good.test, O=Good, Inc., C=XX" && has(r.certificateIssuer, "Test Intermediate"));
    CHECK(http::get(at("https", "/hello", "127.0.0.1")).ok());
    CHECK(http::get(at("https", "/hello", "b\xc3\xbc" "cher.test")).ok());
    r = http::get(at("https", "/hello", "wrong.test"));
    CHECK(r.status == 0 && r.kind == ErrorKind::Certificate && has(r.error, "does not belong to wrong.test"));
    r = http::get(at("https-expired", "/hello"));
    CHECK(r.kind == ErrorKind::Certificate && has(r.error, "expired"));
    Request q;
    q.url = "https://localhost:" + std::to_string(port_of("http")) + "/";
    r = http::fetch(q);
    CHECK(r.kind == ErrorKind::Tls);
    q.url = at("https", "/echo");
    q.method = "POST";
    q.body = std::string(500000, 'y');
    CHECK(http::fetch(q).body.ends_with(q.body));
    // The body ends with the connection, which breaks: no silent truncation.
    r = http::get(at("https", "/gzip"));
    CHECK(r.ok() && r.body.size() > 100000);
}

static void test_timeouts() {
    Request q;
    q.url = at("http", "/slow");
    q.timeoutMs = 300;
    int64_t start = nowMs();
    Response r = http::fetch(q);
    CHECK(r.status == 0 && r.kind == ErrorKind::Timeout && nowMs() - start < 2000);
    q.url = at("https", "/stall");
    start = nowMs();
    r = http::fetch(q);
    CHECK(r.kind == ErrorKind::Timeout && r.body == "some" && nowMs() - start < 2000);
    // Slow but steady is fine, unless there is a limit for everything.
    q.url = at("http", "/drip");
    r = http::fetch(q);
    CHECK(r.ok() && r.body == "..........");
    for (const char* server : {"http", "https"}) {
        q.url = at(server, "/drip");
        q.totalMs = 400;
        start = nowMs();
        r = http::fetch(q);
        CHECK(r.kind == ErrorKind::Timeout && nowMs() - start < 900);
        // Cancelled while nothing arrives.
        q.totalMs = 0;
        q.timeoutMs = 20000;
        q.url = at(server, "/slow");
        int calls = 0;
        q.onProgress = [&](uint64_t, uint64_t) { return ++calls < 3; };
        start = nowMs();
        r = http::fetch(q);
        CHECK(r.kind == ErrorKind::Cancelled && nowMs() - start < 3000);
        q.onProgress = nullptr;
        q.timeoutMs = 300;
    }
}

static std::string cookies(const std::string& url) { return http::get(url).body; }
static void set(const std::string& server, const std::string& host, std::string text, const std::string& path = "/set") {
    std::string encoded;
    char hex[4];
    for (char c : text) snprintf(hex, sizeof(hex), "%%%02X", (unsigned char)c), encoded += hex;
    http::get(at(server, path + "?c=" + encoded, host));
}
static void test_cookies() {
    int64_t when;
    for (const char* text : {"Sun, 06 Nov 1994 08:49:37 GMT", "Sunday, 06-Nov-94 08:49:37 GMT", "Sun Nov  6 08:49:37 1994"})
        CHECK(parseCookieDate(text, &when) && when == 784111777);
    CHECK(!parseCookieDate("yesterday", &when) && !parseCookieDate("06 Nov 1994", &when) && !parseCookieDate("", &when));
    CHECK(!parseCookieDate("06 Nov 1994 25:00:00", &when) && !parseCookieDate("99 Nov 1994 01:00:00", &when));
    for (const char* name : {"com", "test", "co.uk", "com.au", "github.io", "org"}) CHECK(isPublicSuffix(name));
    for (const char* name : {"example.com", "bbc.co.uk", "me.github.io", "t.co"}) CHECK(!isPublicSuffix(name));

    http::clearCookies();
    set("http", "a.site.test", "one=1");
    SAME(cookies(at("http", "/cookies", "a.site.test")), "one=1");
    SAME(cookies(at("http", "/cookies", "b.site.test")), "-");
    SAME(cookies(at("https", "/cookies", "good.test")), "-");
    set("http", "a.site.test", "two=2; Domain=.Site.Test; Path=/cookies");
    SAME(cookies(at("http", "/cookies/x", "a.site.test")), "two=2; one=1");
    SAME(cookies(at("http", "/cookies", "b.site.test")), "two=2");
    SAME(cookies(at("http", "/cookies", "evilsite.test")), "-");
    SAME(http::get(at("http", "/echo", "b.site.test")).body.find("two=2") == std::string::npos ? "" : "leaked", "");
    // Refused: other domains, top-level domains, secure without encryption
    set("http", "a.site.test", "x=1; Domain=other.test");
    set("http", "a.site.test", "x=1; Domain=test");
    set("http", "a.site.test", "x=1; Domain=b.site.test");
    set("http", "a.site.test", "x=1; Secure");
    set("http", "a.site.test", "__Host-x=1; Path=/");
    set("http", "a.site.test", "nonsense");
    set("http", "a.site.test", "=noname");
    SAME(cookies(at("http", "/cookies", "a.site.test")), "two=2; one=1");
    // Replacing, deleting
    set("http", "a.site.test", "one=new value");
    SAME(cookies(at("http", "/cookies", "a.site.test")), "two=2; one=new value");
    set("http", "a.site.test", "one=; Max-Age=0");
    set("http", "a.site.test", "two=; Domain=site.test; Path=/cookies; Expires=Thu, 01 Jan 1970 00:00:00 GMT");
    SAME(cookies(at("http", "/cookies", "a.site.test")), "-");
    // Secure ones
    set("https", "localhost", "s=1; Secure; HttpOnly");
    SAME(cookies(at("https", "/cookies")), "s=1");
    SAME(cookies(at("http", "/cookies")), "-");
    set("http", "localhost", "s=stolen");
    SAME(cookies(at("https", "/cookies")), "s=1");
    // Default path
    set("http", "p.test", "d=1", "/set/deep/er");
    SAME(cookies(at("http", "/cookies", "p.test")), "-");

    // Kept in a file only when they have a date
    const std::string file = std::string(test_dir) + "/cookies.txt";
    http::setCookieFile(file);
    SAME(cookies(at("https", "/cookies")), "-");
    set("http", "k.test", "keep=me; Max-Age=1000");
    set("http", "k.test", "session=1");
    SAME(cookies(at("http", "/cookies", "k.test")), "keep=me; session=1");
    http::setCookieFile("");
    SAME(cookies(at("http", "/cookies", "k.test")), "-");
    CHECK(has(slurp(file), "keep\tme\n") && !has(slurp(file), "session"));
    struct stat st;
    CHECK(stat(file.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    http::setCookieFile(file);
    SAME(cookies(at("http", "/cookies", "k.test")), "keep=me");
    http::clearCookies();
    CHECK(!has(slurp(file), "keep"));
    // A damaged file is no danger.
    FILE* f = fopen(file.c_str(), "w");
    fprintf(f, "a\tb\n\t\t\t\t\t\t\t\nk.test\t1\t/\t0\t0\t99999999999\tgood\tyes\nk.test\t1\t/\t0\t0\t-5\tbad\tno\nk.test\t1\tx\t0\t0\t99999999999\tbad\tno\n"
               "k.test\t1\t/\t0\t0\t99999999999\tbad\tno\textra\n");
    for (int i = 0; i < 1000; i++) fputc(i * 37 & 255, f);
    fclose(f);
    http::setCookieFile(file);
    SAME(cookies(at("http", "/cookies", "k.test")), "good=yes");
    http::clearCookies();
    http::setCookieFile("");
    // A flood does not grow without limit.
    for (int i = 0; i < 300; i++) storeCookies([] { Url u; Url::parse("http://flood.test/", &u); return u; }(),
                                               {{"Set-Cookie", "n" + std::to_string(i) + "=1"}});
    Url flood;
    Url::parse("http://flood.test/", &flood);
    std::string all = cookiesFor(flood);
    CHECK(has(all, "n299=1") && has(all, "n200=1") && !has(all, "n199=1"));
    http::clearCookies();
}

static int files() {
    int count = 0;
    DIR* d = opendir((std::string(test_dir) + "/dl").c_str());
    while (d && readdir(d)) count++;
    closedir(d);
    return count - 2;
}
static void test_downloads() {
    const std::string dir = std::string(test_dir) + "/dl", path = dir + "/out.bin", want = slurp(std::string(test_dir) + "/file");
    std::string error;
    mkdir(dir.c_str(), 0755);
    uint64_t last = 0, whole = 0;
    CHECK(http::download(at("http", "/file"), path, &error, [&](uint64_t a, uint64_t b) { last = a, whole = b; return true; }));
    CHECK(slurp(path) == want && files() == 1 && last == want.size() && whole == want.size() && error.empty());
    // An existing file stays when the download fails.
    CHECK(!http::download(at("http", "/status/404"), path, &error) && has(error, "404") && slurp(path) == want && files() == 1);
    CHECK(!http::download(at("closed", "/x"), path, &error) && slurp(path) == want && files() == 1);
    CHECK(!http::download(at("http", "/file"), dir + "/no/such/dir", &error) && has(error, "can not be created"));
    CHECK(!http::download(at("http", "/file"), path, &error, [](uint64_t done, uint64_t) { return done < 1000; }) && error == "Cancelled" && files() == 1);
    // Interrupted and resumed
    http::get(at("http", "/ranges"));
    CHECK(http::download(at("http", "/flaky"), dir + "/a", &error) && slurp(dir + "/a") == want);
    SAME(http::get(at("http", "/ranges")).body, "- bytes=250000- bytes=500000-");
    CHECK(http::download(at("http", "/flaky-plain"), dir + "/b", &error) && slurp(dir + "/b") == want);
    CHECK(http::download(at("http", "/flaky-changed"), dir + "/c", &error) && slurp(dir + "/c") == std::string(want.rbegin(), want.rend()));
    CHECK(http::download(at("http", "/flaky-liar"), dir + "/d", &error) && slurp(dir + "/d") == want);
    CHECK(http::download(at("https", "/flaky/tls"), dir + "/e", &error) && slurp(dir + "/e") == want);
    CHECK(!http::download(at("http", "/hopeless"), dir + "/f", &error) && !error.empty() && files() == 6);
    // Compressed files arrive as they are (the server ignores the request).
    CHECK(http::download(at("http", "/gzip"), dir + "/g", &error) && slurp(dir + "/g").starts_with("\x1f\x8b"));
    if (access("/dev/full", W_OK) == 0) {
        symlink("/dev/full", (dir + "/h.part").c_str());            // a planted link is not followed
        CHECK(http::download(at("http", "/hello"), dir + "/h", &error) && slurp(dir + "/h") == "Hello, world!\n");
    }
}

static void* worker(void* arg) {
    long* good = (long*)arg;
    for (int i = 0; i < 25; i++) {
        *good += http::get(at(i % 2 ? "http" : "https", "/hello")).body == "Hello, world!\n";
        set("http", "thread.test", "t" + std::to_string(i) + "=1");
    }
    return nullptr;
}
static void test_threads() {
    pthread_t threads[6];
    long good[6] = {};
    for (int i = 0; i < 6; i++) pthread_create(&threads[i], nullptr, worker, &good[i]);
    for (int i = 0; i < 6; i++) pthread_join(threads[i], nullptr);
    for (long n : good) CHECK(n == 25);
}

// --- curl -----------------------------------------------------------------------------
static std::string curlOut, curlErr;
static int curl(std::vector<std::string> args) {
    const std::string out = std::string(test_dir) + "/stdout", err = std::string(test_dir) + "/stderr";
    fflush(stdout);
    http::closeIdleConnections();
    pid_t pid = fork();
    if (pid == 0) {
        std::vector<char*> argv{(char*)"curl"};
        for (std::string& a : args) argv.push_back(a.data());
        argv.push_back(nullptr);
        if (!freopen(out.c_str(), "w", stdout) || !freopen(err.c_str(), "w", stderr)) _exit(99);
        if (chdir((std::string(test_dir) + "/dl").c_str()) < 0) _exit(99);
        int code = curl_main((int)argv.size() - 1, argv.data());
        fflush(stdout);
        fflush(stderr);
        _exit(code);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    curlOut = slurp(out);
    curlErr = slurp(err);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
static void test_curl() {
    const std::string dir = std::string(test_dir) + "/dl", want = slurp(std::string(test_dir) + "/file");
    mkdir(dir.c_str(), 0755);
    CHECK(curl({at("http", "/hello")}) == 0 && curlOut == "Hello, world!\n" && curlErr.empty());
    CHECK(curl({"-s", at("http", "/hello").substr(7), "--", at("http", "/hello")}) == 0 && curlOut == "Hello, world!\nHello, world!\n");
    CHECK(curl({"-o", "x.bin", at("http", "/file")}) == 0 && curlOut.empty() && slurp(dir + "/x.bin") == want);
    CHECK(has(curlErr, "100%  x.bin  625.0 KiB of 625.0 KiB"));
    CHECK(curl({"-sO", at("http", "/file?x=/y")}) == 0 && slurp(dir + "/file") == want && curlErr.empty());
    CHECK(curl({"-O", at("http", "/")}) == 23);
    CHECK(curl({"-s", "-o/nonexistent/x", at("http", "/hello")}) == 23 && curlErr.empty());
    CHECK(curl({at("http", "/redirect/302/1")}) == 0 && curlOut == "moved");
    CHECK(curl({"-L", at("http", "/redirect/302/1")}) == 0 && curlOut.starts_with("GET /echo") && !has(curlOut, "Accept-Encoding"));
    CHECK(curl({"-iL", at("http", "/to?url=/hello")}) == 0 && curlOut.starts_with("HTTP/1.1 302 Found\r\n") &&
          has(curlOut, "\r\n\r\nHTTP/1.1 200 OK\r\n") && curlOut.ends_with("\r\n\r\nHello, world!\n"));
    CHECK(curl({"-I", at("http", "/hello")}) == 0 && curlOut.starts_with("HTTP/1.1 200 OK\r\n") && !has(curlOut, "world"));
    CHECK(curl({at("http", "/status/404")}) == 0 && curlOut == "status page");
    CHECK(curl({"-f", at("http", "/status/404")}) == 22 && curlOut.empty() && has(curlErr, "curl: (22) The requested URL returned error: 404"));
    CHECK(curl({"-fs", at("http", "/status/500")}) == 22 && curlErr.empty());
    CHECK(curl({"-fsS", at("http", "/status/500")}) == 22 && has(curlErr, "500"));
    CHECK(curl({"-d", "a=1", "-d", "b=2", "-A", "me/1", "-H", "X-Y: z", "-H", "Accept:", at("http", "/echo")}) == 0);
    CHECK(curlOut.starts_with("POST ") && curlOut.ends_with("\na=1&b=2") && has(curlOut, "User-Agent: me/1\n") &&
          has(curlOut, "X-Y: z\n") && !has(curlOut, "Accept:") && has(curlOut, "application/x-www-form-urlencoded"));
    CHECK(curl({"-X", "PUT", "--data", "@x.bin", at("http", "/echo")}) == 0 && curlOut.starts_with("PUT "));
    CHECK(curl({"-d", "@missing", at("http", "/echo")}) == 26);
    CHECK(curl({"-v", at("https", "/hello")}) == 0 && has(curlErr, "> GET /hello HTTP/1.1\n") && has(curlErr, "< HTTP/1.1 200 OK\n") &&
          has(curlErr, "* TLS 1.2, ") && curlOut == "Hello, world!\n");
    CHECK(curl({"--max-time", "0.4", at("http", "/slow")}) == 28 && has(curlErr, "curl: (28)"));
    CHECK(curl({"-m", "soon", at("http", "/slow")}) == 2);
    CHECK(curl({}) == 2 && curl({"-k", "x"}) == 2 && has(curlErr, "-k: is unknown") && curl({"--insecure", "x"}) == 2 && curl({"-o"}) == 2);
    CHECK(curl({"--help"}) == 0 && curlOut.starts_with("Usage: curl") && curl({"-V"}) == 0 && has(curlOut, "0.2-test"));
    CHECK(curl({"http://a b/"}) == 3 && curl({"ftp://localhost/"}) == 1 && curl({"http://nowhere.example/"}) == 6);
    CHECK(curl({at("closed", "/")}) == 7 && curl({at("raw", "/garbage")}) == 8 && curl({at("raw", "/truncated")}) == 18 && curlOut == "hello");
    CHECK(curl({"-L", at("http", "/redirect/302/60")}) == 47 && curl({at("raw", "/empty")}) == 52);
    CHECK(curl({at("https", "/", "wrong.test")}) == 60 && curl({"https://localhost:" + std::to_string(port_of("http"))}) == 35);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    start_servers("tests/host/http/httpserver.py");
    static const struct {
        const char* name;
        void (*run)();
    } tests[] = {{"url", test_url}, {"basics", test_basics}, {"callbacks", test_callbacks}, {"redirects", test_redirects},
                 {"compression", test_compression}, {"malformed", test_malformed}, {"fuzz", test_fuzz}, {"pool", test_pool},
                 {"https", test_https}, {"timeouts", test_timeouts}, {"cookies", test_cookies}, {"downloads", test_downloads},
                 {"threads", test_threads}, {"curl", test_curl}};
    for (const auto& t : tests) {
        if (argc > 1 && strcmp(argv[argc - 1], t.name)) continue;
        printf("%s\n", t.name);
        t.run();
    }
    http::closeIdleConnections();
    return finish();
}
