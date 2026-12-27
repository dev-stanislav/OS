// Clipboard, drag and drop, file watches.
#include <minikit/minikit.h>

#include <minios.h>
#include <fcntl.h>
#include <unistd.h>

#include <cmath>

#include "../core/theme.h"
#include "private.h"

namespace mk {

// --- Clipboard ------------------------------------------------------------------------
namespace clipboard {

std::function<void()> onChange;
static DataBundle local;                    // without a window server

void set(DataBundle data)
{
    Connection* c = connection();
    if (!c) {
        local = std::move(data);
        if (onChange) onChange();
        return;
    }
    auto m = message<luma_data>(LUMA_CLIPBOARD_SET);
    SharedMemory memory;
    if (packBundle(data, &m, &memory)) {
        c->send(&m, sizeof(m), memory.fd);
        appPrivate()->clipboardFormats = std::move(data);   // until the server confirms
    } else {
        base::logError("clipboard contents are too large");
    }
    memory.release();
}
void setText(std::string text) { set(DataBundle::text(std::move(text))); }

bool has(const char* mime)
{
    return connection() ? appPrivate()->clipboardFormats.has(mime) : local.has(mime);
}

void get(const char* mime, std::function<void(std::string data)> done)
{
    if (!has(mime)) {
        if (done) done("");
        return;
    }
    Connection* c = connection();
    if (!c) {
        std::string data = *local.get(mime);
        if (done) done(std::move(data));
        return;
    }
    auto m = message<luma_clipboard_get>(LUMA_CLIPBOARD_GET);
    copyText(m.mime, mime);
    c->send(&m, sizeof(m));
    appPrivate()->clipboardWaits.push_back({mime, std::move(done)});
}
void getText(std::function<void(std::string text)> done)
{
    get("text/plain", [done = std::move(done)](std::string text) {
        if (!base::utf8Valid(text)) text.clear();           // from another program
        if (done) done(std::move(text));
    });
}

}  // namespace clipboard

// --- Dragging out ----------------------------------------------------------------------------
void View::startDrag(const DataBundle& data, const Image& image, Point hotSpot, int actions,
                     std::function<void(int action)> done)
{
    Window* w = window();
    Application::Private* a = appPrivate();
    Connection* c = connection();
    if (!w || !c || a->drag.active || !w->d->created) {
        if (done) done(DropNone);
        return;
    }
    DragSession& drag = a->drag;
    auto m = message<luma_data>(LUMA_DRAG_START, w->d->id);
    if (!packBundle(data, &m, &drag.memory)) {
        if (done) done(DropNone);
        return;
    }
    if (image) {
        // Given in logical units per pixel of the layout scale: used as it is.
        int width = std::min(image.width(), 1024), height = std::min(image.height(), 1024);
        size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
        if (drag.icon.create("drag", bytes)) {
            gfx_surface s = gfx_surface_wrap(static_cast<uint32_t*>(drag.icon.data), width, height, width, false);
            gfx_copy(&s, 0, 0, image.surface(), {0, 0, width, height});
            drag.iconBuffer = a->nextId++;
            auto b = message<luma_buffer_create>(LUMA_BUFFER_CREATE);
            b.buffer = drag.iconBuffer;
            b.width = width;
            b.height = height;
            b.stride = width * 4;
            c->send(&b, sizeof(b), drag.icon.fd);
            drag.icon.closeFd();
            m.icon = drag.iconBuffer;
            m.icon_x = static_cast<int32_t>(std::lround(hotSpot.x * layoutScale));
            m.icon_y = static_cast<int32_t>(std::lround(hotSpot.y * layoutScale));
        }
    }
    m.actions = static_cast<uint32_t>(actions & 7);
    c->send(&m, sizeof(m), drag.memory.fd);
    drag.active = true;
    drag.source = this;
    drag.done = std::move(done);
    // The server has the pointer now; no mouseUp() will come.
    w->d->capture = nullptr;
}

// --- Watching files ------------------------------------------------------------------------------
FileWatch::FileWatch(const std::string& path, std::function<void()> fn)
    : fd_(minios_fs_watch(path.c_str(), O_CLOEXEC | FSW_CREATE | FSW_DELETE | FSW_MODIFY | FSW_ATTRIB | FSW_RENAME)), id_(0)
{
    if (fd_ < 0) return;
    // Many events come together (unpacking an archive): the first one starts a
    // short wait and all that follow are answered by one call.
    struct State {
        std::function<void()> fn;
        int timer = 0, watch = 0;
        ~State() { if (timer) EventLoop::get().stopTimer(timer); }
    };
    auto state = std::make_shared<State>();
    state->fn = std::move(fn);
    std::weak_ptr<State> weak = state;
    id_ = EventLoop::get().watch(fd_, true, false, [fd = fd_, state, weak] {
        struct fs_event event;
        // The end of the stream would keep the descriptor readable for ever.
        if (read(fd, &event, sizeof(event)) <= 0) EventLoop::get().unwatch(state->watch);
        if (state->timer) return;
        state->timer = EventLoop::get().startTimer(150, false, [weak] {
            auto s = weak.lock();
            if (!s) return;
            s->timer = 0;
            if (s->fn) s->fn();
        });
    });
    state->watch = id_;
}
FileWatch::~FileWatch()
{
    if (fd_ < 0) return;
    EventLoop::get().unwatch(id_);
    close(fd_);
}

}  // namespace mk
