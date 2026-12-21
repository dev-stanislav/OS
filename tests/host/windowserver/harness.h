// Test harness: the server runs in this process with a virtual clock and a
// frame in memory; TestClient speaks the real protocol over a socket pair.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <luma/protocol.h>
#include <minios/input.h>

#include "compositor.h"
#include "server.h"

namespace wstest {

struct TestCase {
    const char* name;
    void (*fn)();
};
std::vector<TestCase>& registry();
struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};
#define TEST(name)                                         \
    static void test_##name();                             \
    static wstest::Registrar reg_##name(#name, test_##name); \
    static void test_##name()

extern int failures;
void failAt(const char* file, int line, const char* text);
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) wstest::failAt(__FILE__, __LINE__, #cond);        \
    } while (0)
#define CHECK_EQ(a, b)                                                                      \
    do {                                                                                    \
        long long va_ = (long long)(a), vb_ = (long long)(b);                               \
        if (va_ != vb_) {                                                                   \
            char text_[256];                                                                \
            snprintf(text_, sizeof(text_), "%s == %s (%lld != %lld)", #a, #b, va_, vb_);    \
            wstest::failAt(__FILE__, __LINE__, text_);                                      \
        }                                                                                   \
    } while (0)
// Stops the test when its preconditions are gone (avoids null dereferences).
#define REQUIRE(cond)                                                  \
    do {                                                               \
        if (!(cond)) {                                                 \
            wstest::failAt(__FILE__, __LINE__, #cond);                 \
            return;                                                    \
        }                                                              \
    } while (0)

struct Event {
    std::vector<uint8_t> data;
    int fd = -1;
    uint16_t type() const { return ((const luma_header*)data.data())->type; }
    uint32_t window() const { return ((const luma_header*)data.data())->window; }
    template <class T> const T& as() const { return *(const T*)data.data(); }
};

class Fixture;

struct WinState {
    ws::Rect rect;
    uint32_t state = 0, serial = 0, workspace = 0;
    uint32_t buffer = 0;                // committed buffer id
    int bufW = 0, bufH = 0;
    uint32_t color = 0;
    bool closed = false, popupDone = false;
    int frames = 0;
};

class TestClient {
public:
    // token: -1 ordinary application, 0 login window, 1 shell, 2 capture tool.
    TestClient(Fixture& f, const char* appId, int token = -1, bool hello = true);
    ~TestClient();
    Fixture& f;
    int fd = -1;
    uint32_t id = 0, rights = 0;
    luma_screen screen{};
    bool disconnected = false;
    bool autoCommit = true;             // redraw at every new size, like a real client
    std::vector<Event> events;
    std::map<uint32_t, WinState> wins;
    uint32_t nextWindow = 1, nextBuffer = 1;
    luma_error lastError{};

    bool sendRaw(const void* data, size_t size, int passFd = -1);
    template <class T> bool sendMsg(T& m, uint16_t type, uint32_t window = 0, int passFd = -1)
    {
        m.h.type = type;
        m.h.reserved = 0;
        m.h.window = window;
        return sendRaw(&m, sizeof(m), passFd);
    }
    void sendHeader(uint16_t type, uint32_t window = 0);
    void sendValue(uint16_t type, uint32_t window, uint32_t value);
    bool drain();                       // reads what has arrived; true if anything came
    // First queued event of the type (and window), removed from the queue.
    bool take(uint16_t type, Event* out = nullptr, uint32_t window = 0);
    int count(uint16_t type, uint32_t window = 0) const;
    void clearEvents();

    // A window with a committed buffer of one colour.
    uint32_t window(int w, int h, uint32_t color = 0xff808080, uint32_t kind = LUMA_KIND_NORMAL,
                    uint32_t flags = LUMA_WF_RESIZABLE | LUMA_WF_MINIMIZABLE | LUMA_WF_CLOSABLE |
                                     LUMA_WF_ZOOMABLE,
                    uint32_t parent = 0, int radius = 0, int x = LUMA_AUTO, int y = LUMA_AUTO);
    uint32_t create(const luma_window_create& m);       // no buffer yet
    uint32_t buffer(int w, int h, uint32_t color, bool opaque = true, int* fdOut = nullptr);
    void commit(uint32_t win, uint32_t buf, uint32_t flags = 0, const ws::Rect* damage = nullptr);
    void paint(uint32_t win, uint32_t color, bool opaque = true);   // new buffer at the configured size
    void destroy(uint32_t win);
    uint32_t gid(uint32_t win) const;   // global id, 0 if the server does not know it
    ws::Window* server(uint32_t win) const;

private:
    void handle(Event& e);
    std::map<uint32_t, std::pair<int, int>> bufferSize_;
};

class Fixture {
public:
    explicit Fixture(int w = 640, int h = 480);
    ~Fixture();
    std::unique_ptr<ws::Server> server;
    std::string dir;
    std::vector<TestClient*> clients;
    void pump();                        // exchange messages until quiet
    void settle(int ms = 3000);         // ... and let animations finish (virtual time)
    void advance(int ms);
    uint32_t pixel(int x, int y);       // of the composed screen, 0x00RRGGBB
    void move(int x, int y) { server->inputPosition(x, y); pump(); }
    void click(int x, int y, uint32_t button = 1);
    void press(uint32_t button = 1) { server->inputButton(button, true); pump(); }
    void release(uint32_t button = 1) { server->inputButton(button, false); pump(); }
    void key(uint32_t code, bool down) { server->inputKey(code, down); pump(); }
    void tap(uint32_t code) { key(code, true); key(code, false); }
    void chord(std::initializer_list<uint32_t> mods, uint32_t code);
    bool verify();                      // incremental composition == full composition
    void setPref(const char* domain, const char* key, const char* value);
};

int openFdCount();
uint32_t rgb(uint32_t pixel);

}  // namespace wstest
