// Clipboard and drag and drop.
#include <minios.h>
#include <sys/mman.h>
#include <unistd.h>

#include "harness.h"

using namespace wstest;
using ws::Rect;

namespace {
int dataFd(const std::string& bytes)
{
    int fd = minios_shm_create("data", bytes.size() ? bytes.size() : 1);
    if (pwrite(fd, bytes.data(), bytes.size(), 0) != (ssize_t)bytes.size()) abort();
    return fd;
}
luma_data formats(std::initializer_list<std::pair<const char*, std::pair<uint32_t, uint32_t>>> list)
{
    luma_data m{};
    for (auto& f : list) {
        snprintf(m.formats[m.count].mime, sizeof(m.formats[m.count].mime), "%s", f.first);
        m.formats[m.count].offset = f.second.first;
        m.formats[m.count].size = f.second.second;
        m.count++;
    }
    return m;
}
std::string readFormat(const Event& e, uint32_t index)
{
    const luma_data& d = e.as<luma_data>();
    if (e.fd < 0 || index >= d.count) return "<nothing>";
    std::string out(d.formats[index].size, 0);
    if (pread(e.fd, out.data(), out.size(), d.formats[index].offset) != (ssize_t)out.size()) return "<short>";
    return out;
}
uint32_t pressSerial(TestClient& c, uint32_t win)
{
    Event e;
    uint32_t serial = 0;
    while (c.take(LUMA_POINTER, &e, win))
        if (e.as<luma_pointer>().kind == LUMA_POINTER_DOWN) serial = e.as<luma_pointer>().serial;
    return serial;
}
}  // namespace

TEST(clipboard_set_get_and_survives_the_owner)
{
    Fixture f;
    TestClient b(f, "b");
    Event e;
    {
        TestClient a(f, "a");
        int fd = dataFd("hello<b>hello</b>");
        luma_data m = formats({{"text/plain", {0, 5}}, {"text/html", {5, 12}}});
        a.sendMsg(m, LUMA_CLIPBOARD_SET, 0, fd);
        f.pump();
        // The owner scribbles over its memory afterwards: readers get the original.
        if (pwrite(fd, "XXXXX", 5, 0) != 5) abort();
        close(fd);
        // Everybody learns what is on offer, sizes included.
        REQUIRE(b.take(LUMA_CLIPBOARD_CHANGED, &e));
        CHECK_EQ(e.as<luma_data>().count, 2);
        CHECK(!strcmp(e.as<luma_data>().formats[1].mime, "text/html"));
        CHECK_EQ(e.as<luma_data>().formats[1].size, 12);
        CHECK(e.fd < 0);
        CHECK(a.take(LUMA_CLIPBOARD_CHANGED));
    }
    f.pump();                                   // the owner is gone
    luma_clipboard_get g{};
    strcpy(g.mime, "text/plain");
    b.sendMsg(g, LUMA_CLIPBOARD_GET);
    f.pump();
    REQUIRE(b.take(LUMA_CLIPBOARD_DATA, &e));
    CHECK_EQ(e.as<luma_data>().count, 1);
    CHECK(readFormat(e, 0) == "hello");
    close(e.fd);
    // All formats at once with an empty name.
    g = luma_clipboard_get{};
    b.sendMsg(g, LUMA_CLIPBOARD_GET);
    f.pump();
    REQUIRE(b.take(LUMA_CLIPBOARD_DATA, &e));
    CHECK_EQ(e.as<luma_data>().count, 2);
    CHECK(readFormat(e, 1) == "<b>hello</b>");
    // Each reader has a private copy: writing into it changes nothing for others.
    void* p = mmap(nullptr, 17, PROT_READ | PROT_WRITE, MAP_SHARED, e.fd, 0);
    if (p != MAP_FAILED) memset(p, '!', 17), munmap(p, 17);
    close(e.fd);
    strcpy(g.mime, "text/html");
    b.sendMsg(g, LUMA_CLIPBOARD_GET);
    f.pump();
    REQUIRE(b.take(LUMA_CLIPBOARD_DATA, &e));
    CHECK(readFormat(e, 0) == "<b>hello</b>");
    close(e.fd);
    // A format that is not there: an answer without data.
    strcpy(g.mime, "image/png");
    b.sendMsg(g, LUMA_CLIPBOARD_GET);
    f.pump();
    REQUIRE(b.take(LUMA_CLIPBOARD_DATA, &e));
    CHECK_EQ(e.as<luma_data>().count, 0);
    CHECK(e.fd < 0);
    // A client that connects later is told what is there.
    TestClient late(f, "late");
    REQUIRE(late.take(LUMA_CLIPBOARD_CHANGED, &e));
    CHECK_EQ(e.as<luma_data>().count, 2);

    // Lies about the data are refused.
    TestClient liar(f, "liar");
    int fd = dataFd("tiny");
    luma_data bad = formats({{"text/plain", {2, 100}}});
    liar.sendMsg(bad, LUMA_CLIPBOARD_SET, 0, fd);
    close(fd);
    f.pump();
    CHECK(liar.disconnected);
    TestClient liar2(f, "liar2");
    fd = dataFd("tiny");
    bad = formats({{"text/plain", {0xfffffff0u, 0x20}}});       // offset + size wraps in 32 bits
    liar2.sendMsg(bad, LUMA_CLIPBOARD_SET, 0, fd);
    close(fd);
    f.pump();
    CHECK(liar2.disconnected);
    CHECK_EQ(f.server->clipboard.formats.size(), 2);
}

TEST(drag_and_drop_between_applications)
{
    Fixture f;
    TestClient src(f, "src"), dst(f, "dst");
    uint32_t sw = src.window(200, 200, 0xffaa0000, LUMA_KIND_NORMAL, 0, 0, 0, 20, 20);
    uint32_t dw = dst.window(200, 200, 0xff0000aa, LUMA_KIND_NORMAL, 0, 0, 0, 400, 20);
    src.clearEvents();
    f.move(100, 100);
    f.press();
    CHECK(pressSerial(src, sw) != 0);
    uint32_t icon = src.buffer(24, 24, 0xffffff00);
    int fd = dataFd("/Users/ann/a.txt");
    luma_data m = formats({{"text/uri-list", {0, 16}}});
    m.actions = LUMA_DROP_COPY | LUMA_DROP_MOVE;
    m.icon = icon;
    m.icon_x = 4;
    m.icon_y = 4;
    src.sendMsg(m, LUMA_DRAG_START, sw, fd);
    close(fd);
    f.pump();
    CHECK(f.server->dnd.active);
    // The source window lost the pointer; it enters as a drag target instead.
    Event e;
    bool left = false;
    while (src.take(LUMA_POINTER, &e, sw)) left = left || e.as<luma_pointer>().kind == LUMA_POINTER_LEAVE;
    CHECK(left);
    CHECK(src.take(LUMA_DRAG_ENTER, &e, sw));
    // The icon follows the pointer.
    f.move(300, 150);
    f.settle();
    CHECK((f.pixel(300, 150) >> 16) > 0xc0);
    CHECK(src.take(LUMA_DRAG_LEAVE, nullptr, sw));
    CHECK(f.verify());
    // Over the other window: enter with the offer, then moves.
    f.move(450, 100);
    REQUIRE(dst.take(LUMA_DRAG_ENTER, &e, dw));
    CHECK_EQ(e.as<luma_data>().x, 50);
    CHECK_EQ(e.as<luma_data>().y, 80);
    CHECK_EQ(e.as<luma_data>().actions, LUMA_DROP_COPY | LUMA_DROP_MOVE);
    CHECK_EQ(e.as<luma_data>().count, 1);
    CHECK_EQ(e.as<luma_data>().formats[0].size, 16);
    CHECK(e.fd < 0);                            // no data before the drop
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_NOT_ALLOWED);
    f.move(460, 110);
    CHECK(dst.take(LUMA_DRAG_MOVE, &e, dw));
    // No ordinary pointer events during a drag.
    CHECK_EQ(dst.count(LUMA_POINTER), 0);
    dst.sendValue(LUMA_DRAG_STATUS, dw, LUMA_DROP_COPY);
    f.pump();
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_GRABBING);
    // An action that was not offered is no acceptance.
    dst.sendValue(LUMA_DRAG_STATUS, dw, LUMA_DROP_LINK);
    f.pump();
    CHECK_EQ(f.server->dnd.status, 0);
    dst.sendValue(LUMA_DRAG_STATUS, dw, LUMA_DROP_MOVE);
    f.pump();
    f.release();
    REQUIRE(dst.take(LUMA_DRAG_DROP, &e, dw));
    CHECK_EQ(e.as<luma_data>().actions, LUMA_DROP_MOVE);
    CHECK(readFormat(e, 0) == "/Users/ann/a.txt");
    close(e.fd);
    CHECK_EQ(src.count(LUMA_DRAG_ENDED), 0);    // not before the receiver is done
    dst.sendValue(LUMA_DRAG_FINISH, dw, LUMA_DROP_MOVE);
    f.pump();
    REQUIRE(src.take(LUMA_DRAG_ENDED, &e));
    CHECK_EQ(e.as<luma_value>().value, LUMA_DROP_MOVE);
    CHECK(!f.server->dnd.active && !f.server->dnd.dropped);
    f.settle();
    CHECK(f.verify());
    // The pointer works normally again.
    dst.clearEvents();
    f.move(470, 120);
    CHECK(dst.count(LUMA_POINTER) > 0);
}

TEST(drag_refused_cancelled_and_orphaned)
{
    Fixture f;
    TestClient dst(f, "dst");
    uint32_t dw = dst.window(200, 200, 0xff0000aa, LUMA_KIND_NORMAL, 0, 0, 0, 400, 20);
    auto start = [&](TestClient& src, uint32_t sw) {
        src.clearEvents();
        f.move(100, 100);
        f.press();
        int fd = dataFd("x");
        luma_data m = formats({{"text/plain", {0, 1}}});
        m.actions = LUMA_DROP_COPY;
        src.sendMsg(m, LUMA_DRAG_START, sw, fd);
        close(fd);
        f.pump();
    };
    Event e;
    {
        TestClient src(f, "src");
        uint32_t sw = src.window(200, 200, 0xffaa0000, LUMA_KIND_NORMAL, 0, 0, 0, 20, 20);
        // Released over a window that did not accept: cancelled.
        start(src, sw);
        f.move(450, 100);
        f.release();
        CHECK(dst.take(LUMA_DRAG_ENTER, nullptr, dw));
        CHECK(dst.take(LUMA_DRAG_LEAVE, nullptr, dw));
        CHECK_EQ(dst.count(LUMA_DRAG_DROP), 0);
        REQUIRE(src.take(LUMA_DRAG_ENDED, &e));
        CHECK_EQ(e.as<luma_value>().value, 0);
        // Escape cancels.
        start(src, sw);
        f.move(450, 100);
        dst.sendValue(LUMA_DRAG_STATUS, dw, LUMA_DROP_COPY);
        f.pump();
        f.tap(KEY_ESC);
        CHECK(!f.server->dnd.active);
        REQUIRE(src.take(LUMA_DRAG_ENDED, &e));
        CHECK_EQ(e.as<luma_value>().value, 0);
        CHECK(dst.take(LUMA_DRAG_LEAVE, nullptr, dw));
        f.release();
        // Without a held button a drag cannot start; the client is told at once.
        int fd = dataFd("x");
        luma_data m = formats({{"text/plain", {0, 1}}});
        m.actions = LUMA_DROP_COPY;
        src.sendMsg(m, LUMA_DRAG_START, sw, fd);
        close(fd);
        f.pump();
        CHECK(!f.server->dnd.active);
        CHECK(src.take(LUMA_DRAG_ENDED));
        // The receiver takes the drop and never finishes: given up after a while.
        start(src, sw);
        f.move(450, 100);
        dst.sendValue(LUMA_DRAG_STATUS, dw, LUMA_DROP_COPY);
        f.pump();
        f.release();
        CHECK(dst.take(LUMA_DRAG_DROP));
        f.advance(11000);
        REQUIRE(src.take(LUMA_DRAG_ENDED, &e));
        CHECK_EQ(e.as<luma_value>().value, 0);
        // The source dies in the middle of a drag: the target is released.
        dst.clearEvents();
        start(src, sw);
        f.move(450, 100);
        CHECK(dst.take(LUMA_DRAG_ENTER, nullptr, dw));
    }
    f.pump();
    CHECK(!f.server->dnd.active);
    CHECK(dst.take(LUMA_DRAG_LEAVE, nullptr, dw));
    f.release();
    f.settle();
    CHECK_EQ(f.server->shownCursor, LUMA_CURSOR_ARROW);
    CHECK(f.verify());
}
