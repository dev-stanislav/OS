// Clipboard and drag and drop.
#include <errno.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <base/system.h>

#include "server.h"

namespace ws {

// Copies what the message describes out of the client's memory object.
bool Server::takeData(Client* c, uint16_t request, const luma_data& m, int fd, DataObject* out)
{
    out->reset();
    if (m.count > LUMA_MAX_FORMATS) return fail(c, request, EINVAL, "too many formats"), false;
    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size < 0) return fail(c, request, EBADF, "bad data object"), false;
    uint64_t have = (uint64_t)st.st_size, total = 0;
    for (uint32_t i = 0; i < m.count; i++) {
        const luma_format& f = m.formats[i];
        size_t len = strnlen(f.mime, sizeof(f.mime));
        if (!len || len == sizeof(f.mime)) return fail(c, request, EINVAL, "bad format name"), false;
        for (size_t k = 0; k < len; k++)
            if (f.mime[k] <= 0x20 || f.mime[k] >= 0x7f) return fail(c, request, EINVAL, "bad format name"), false;
        if ((uint64_t)f.offset + f.size > have) return fail(c, request, EINVAL, "format beyond the data"), false;
        total += f.size;
    }
    if (total > kMaxClipboard) return fail(c, request, E2BIG, "data too large"), false;
    out->bytes.resize((size_t)total);
    size_t at = 0;
    for (uint32_t i = 0; i < m.count; i++) {
        luma_format f = m.formats[i];
        // pread, not mmap: a file that shrinks meanwhile gives a short read, not a fault.
        if (f.size && !readFully(fd, out->bytes.data() + at, f.size, f.offset)) {
            out->reset();
            return fail(c, request, EIO, "data object shrank"), false;
        }
        f.offset = (uint32_t)at;
        at += f.size;
        out->formats.push_back(f);
    }
    return true;
}

int Server::exportData(luma_data& m, const DataObject& d, const char* onlyMime, bool withBytes)
{
    m.count = 0;
    size_t total = 0;
    for (const luma_format& f : d.formats) {
        if (onlyMime && *onlyMime && strncmp(f.mime, onlyMime, sizeof(f.mime)) != 0) continue;
        luma_format o = f;
        o.offset = withBytes ? (uint32_t)total : 0;
        total += f.size;
        m.formats[m.count++] = o;
    }
    if (!withBytes || !m.count) return -1;
    // Every receiver gets its own copy: nobody can disturb anybody else.
    int fd = createShm("luma-data", total ? total : 1);
    if (fd < 0) {
        m.count = 0;
        return -1;
    }
    if (total) {
        void* p = mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p == MAP_FAILED) {
            close(fd);
            m.count = 0;
            return -1;
        }
        size_t at = 0;
        for (const luma_format& f : d.formats) {
            if (onlyMime && *onlyMime && strncmp(f.mime, onlyMime, sizeof(f.mime)) != 0) continue;
            memcpy((char*)p + at, d.bytes.data() + f.offset, f.size);
            at += f.size;
        }
        munmap(p, total);
    }
    return fd;
}

// --- Clipboard ---------------------------------------------------------------------
void Server::onClipboardSet(Client* c, const luma_data& m, int fd)
{
    DataObject d;
    if (!takeData(c, LUMA_CLIPBOARD_SET, m, fd, &d)) return;
    clipboard = std::move(d);
    clipboardOwner = c->id;
    sendClipboardChanged();
}

void Server::sendClipboardChanged(Client* only)
{
    luma_data m{};
    exportData(m, clipboard, nullptr, false);
    m.h.type = LUMA_CLIPBOARD_CHANGED;
    for (auto& c : clients) {
        if (!c->hello || c->dead || (only && c.get() != only)) continue;
        send(c.get(), &m, sizeof(m));
    }
}

void Server::onClipboardGet(Client* c, const luma_clipboard_get& m)
{
    char mime[sizeof(m.mime) + 1] = {0};
    memcpy(mime, m.mime, sizeof(m.mime));
    luma_data r{};
    int fd = exportData(r, clipboard, mime, true);
    sendMsg(c, r, LUMA_CLIPBOARD_DATA, 0, fd);
}

// --- Drag and drop -----------------------------------------------------------------
void Server::sendDrag(Window* to, uint16_t type)
{
    if (type == LUMA_DRAG_LEAVE) {
        luma_header h{LUMA_DRAG_LEAVE, 0, to->id};
        send(to->client, &h, sizeof(h));
        return;
    }
    luma_data m{};
    int fd = exportData(m, dnd.data, nullptr, type == LUMA_DRAG_DROP);
    m.x = px - to->rect.x;
    m.y = py - to->rect.y;
    m.actions = type == LUMA_DRAG_DROP ? dnd.status : dnd.actions;
    m.mods = mods;
    sendMsg(to->client, m, type, to->id, fd);
}

void Server::onDragStart(Client* c, Window* w, const luma_data& m, int fd)
{
    DataObject d;
    if (!takeData(c, LUMA_DRAG_START, m, fd, &d)) return;
    if (!m.actions || (m.actions & ~(uint32_t)(LUMA_DROP_COPY | LUMA_DROP_MOVE | LUMA_DROP_LINK)))
        return fail(c, LUMA_DRAG_START, EINVAL, "bad drop actions");
    Buffer* icon = nullptr;
    if (m.icon) {
        auto it = c->buffers.find(m.icon);
        if (it == c->buffers.end()) return fail(c, LUMA_DRAG_START, ENOENT, "no such icon buffer");
        if (it->second->window) return fail(c, LUMA_DRAG_START, EBUSY, "icon buffer is shown in a window");
        icon = it->second.get();
    }
    // A drag starts from a press that is still held in one of the client's
    // windows; anything else has lost a race and simply ends at once.
    bool held = buttons && grab && grab->client == c && !locked && drag.mode == Interaction::None;
    if (!held || dnd.active) {
        sendValue(c, LUMA_DRAG_ENDED, w->id, 0);
        return;
    }
    if (dnd.dropped) dndEnd(0);         // an unfinished earlier drop
    sendPointer(grab, LUMA_POINTER_LEAVE, 0, 0, 0);
    grab = hover = nullptr;
    dnd = Dnd{};
    dnd.active = true;
    dnd.source = c;
    dnd.sourceWin = w;
    dnd.data = std::move(d);
    dnd.actions = m.actions;
    dnd.icon = icon;
    dnd.hotX = clampv(m.icon_x, -4096, 4096);
    dnd.hotY = clampv(m.icon_y, -4096, 4096);
    dndMotion();
    updateCursor();
    scheduleFrame();
}

void Server::dndMotion()
{
    Window* w = windowAt(px, py, nullptr);
    if (w && modalChild(w)) w = nullptr;
    if (w != dnd.target) {
        if (dnd.target) sendDrag(dnd.target, LUMA_DRAG_LEAVE);
        dnd.target = w;
        dnd.status = 0;
        if (w) sendDrag(w, LUMA_DRAG_ENTER);
    } else if (w) {
        sendDrag(w, LUMA_DRAG_MOVE);
    }
}

void Server::onDragStatus(Client*, Window* w, uint32_t value)
{
    if (!dnd.active || dnd.target != w) return;         // answers to an old position
    uint32_t v = value & dnd.actions;
    dnd.status = v & (~v + 1);          // one action: the lowest offered bit
    updateCursor();
}

void Server::dndRelease()
{
    if (!dnd.active) return;
    if (dnd.target && dnd.status) {
        sendDrag(dnd.target, LUMA_DRAG_DROP);
        dnd.active = false;
        dnd.dropped = true;             // waiting for LUMA_DRAG_FINISH
        dnd.icon = nullptr;
        dnd.deadline = now() + 10000 * kMs;
        pointerMoved();
        scheduleFrame();
        return;
    }
    dndEnd(0);
}

void Server::onDragFinish(Client*, Window* w, uint32_t value)
{
    if (!dnd.dropped || dnd.target != w) return;
    dndEnd(value & dnd.actions);
}

void Server::dndEnd(uint32_t action)
{
    if (!dnd.active && !dnd.dropped) return;
    if (dnd.active && dnd.target) sendDrag(dnd.target, LUMA_DRAG_LEAVE);
    if (dnd.source && !dnd.source->dead)
        sendValue(dnd.source, LUMA_DRAG_ENDED, dnd.sourceWin ? dnd.sourceWin->id : 0, action);
    dnd = Dnd{};
    pointerMoved();
    updateCursor();
    scheduleFrame();
}

void Server::dndWindowGone(Window* w)
{
    if (dnd.sourceWin == w) dnd.sourceWin = nullptr;
    if (dnd.target != w) return;
    dnd.target = nullptr;
    dnd.status = 0;
    if (dnd.dropped) dndEnd(0);         // the receiver vanished with the data
}

void Server::dndClientGone(Client* c)
{
    for (auto& b : c->buffers)
        if (dnd.icon == b.second.get()) dnd.icon = nullptr;
    if (dnd.source != c) return;
    dnd.source = nullptr;
    dnd.sourceWin = nullptr;
    if (dnd.active) dndEnd(0);          // nothing left to drag
}

}  // namespace ws
