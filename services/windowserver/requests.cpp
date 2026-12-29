// Handlers of the ordinary requests.  Sizes and counts were checked by
// dispatch(); everything else a client can get wrong is checked here.
#include <errno.h>
#include <pwd.h>
#include <unistd.h>

#include <base/system.h>

#include "compositor.h"
#include "server.h"

namespace ws {

namespace {
constexpr uint32_t kClientFlags =
    LUMA_WF_RESIZABLE | LUMA_WF_MINIMIZABLE | LUMA_WF_CLOSABLE | LUMA_WF_ZOOMABLE | LUMA_WF_MODAL |
    LUMA_WF_NO_SHADOW | LUMA_WF_NO_FOCUS | LUMA_WF_HIDDEN | LUMA_WF_NO_ANIMATION |
    LUMA_WF_ALL_WORKSPACES | LUMA_WF_GRAB;

bool validKind(uint32_t kind, uint32_t rights)
{
    if (kind <= LUMA_KIND_TOOLTIP) return true;
    if (kind >= LUMA_KIND_DESKTOP && kind <= LUMA_KIND_NOTIFICATION) return rights & LUMA_RIGHT_SHELL;
    return kind == LUMA_KIND_LOCK && (rights & LUMA_RIGHT_LOCK);
}
bool saneRect(const luma_rect& r)
{
    return r.w >= 0 && r.h >= 0 && r.w <= 65536 && r.h <= 65536 && r.x > -65536 && r.x < 65536 &&
           r.y > -65536 && r.y < 65536;
}
bool constantTimeEqual(const uint8_t* a, const uint8_t* b, size_t n)
{
    unsigned diff = 0;
    for (size_t i = 0; i < n; i++) diff |= a[i] ^ b[i];
    return diff == 0;
}
}  // namespace

void Server::onHello(Client* c, const luma_hello& m)
{
    if (m.version != LUMA_PROTOCOL_VERSION) return fail(c, LUMA_HELLO, EPROTO, "unsupported protocol version");
    uint8_t zero[16] = {0};
    if (!constantTimeEqual(m.token, zero, 16)) {
        bool known = false;
        for (int i = 0; i < 3; i++)
            if (constantTimeEqual(m.token, tokens[i], 16)) c->rights = kTokenRights[i], known = true;
        if (!known) info("client %u: unknown token, no rights granted", c->id);
    }
    c->appId = fieldString(m.app_id, sizeof(m.app_id));
    c->appName = fieldString(m.app_name, sizeof(m.app_name));
    if (c->appName.empty()) c->appName = c->appId;
    c->hello = true;

    luma_screen s{};
    s.version = LUMA_PROTOCOL_VERSION;
    s.client = c->id;
    s.rights = c->rights;
    s.width = screen.w;
    s.height = screen.h;
    s.scale = (float)settings.scale;
    s.work = workArea.luma();
    sendMsg(c, s, LUMA_WELCOME, 0);
    if (!clipboard.formats.empty()) sendClipboardChanged(c);
    if (c->isApp()) markApp(c);

    // The desktop shell of a logged-in user: follow that user's settings.
    if ((c->rights & LUMA_RIGHT_SHELL) && c->uid != 0 && c->uid != (uint32_t)getuid()) {
        if (struct passwd* pw = getpwuid((uid_t)c->uid)) {
            if (pw->pw_dir && *pw->pw_dir) {
                openPrefs(pw->pw_dir);
                loadSettings(false);
            }
        }
    }
}

void Server::onWindowCreate(Client* c, const luma_window_create& m)
{
    uint32_t id = m.h.window;
    if (!id) return fail(c, m.h.type, EINVAL, "window id 0");
    if (c->windows.count(id)) return fail(c, m.h.type, EEXIST, "window id in use");
    if (c->windows.size() >= kMaxWindows) return fail(c, m.h.type, ENOSPC, "too many windows");
    if (!validKind(m.kind, c->rights)) return fail(c, m.h.type, EPERM, "window kind not permitted");
    if (m.flags & ~kClientFlags) return fail(c, m.h.type, EINVAL, "unknown window flags");
    if (!saneRect(m.anchor) || m.side > LUMA_LEFT) return fail(c, m.h.type, EINVAL, "bad anchor");
    if (m.rect.w <= 0 || m.rect.h <= 0 || m.rect.w > kMaxBufferSide || m.rect.h > kMaxBufferSide)
        return fail(c, m.h.type, EINVAL, "bad window size");
    if (m.min_w < 0 || m.min_h < 0 || m.max_w < 0 || m.max_h < 0 || m.radius < 0)
        return fail(c, m.h.type, EINVAL, "negative limit");
    Window* parent = nullptr;
    if (m.parent) {
        auto it = c->windows.find(m.parent);
        if (it == c->windows.end()) return fail(c, m.h.type, ENOENT, "no such parent window");
        parent = it->second.get();
    }
    if ((m.kind == LUMA_KIND_POPUP || m.kind == LUMA_KIND_TOOLTIP) && !parent)
        return fail(c, m.h.type, EINVAL, "a popup needs a parent");

    auto owned = std::make_unique<Window>();
    Window* w = owned.get();
    w->client = c;
    w->id = id;
    w->gid = nextWindowGid++;
    w->kind = m.kind;
    w->flags = m.flags;
    w->parent = parent;
    if (parent) parent->children.push_back(w);
    w->title = fieldString(m.title, sizeof(m.title));
    w->minW = m.min_w, w->minH = m.min_h, w->maxW = m.max_w, w->maxH = m.max_h;
    w->radius = m.radius > 256 ? 256 : m.radius;
    w->anchor = Rect(m.anchor);
    w->side = m.side;
    w->workspace = workspace;
    w->rect = constrainSize(w, Rect(0, 0, m.rect.w, m.rect.h));
    bool autoX = m.rect.x == LUMA_AUTO, autoY = m.rect.y == LUMA_AUTO;
    if (!autoX && !autoY && m.kind != LUMA_KIND_POPUP && m.kind != LUMA_KIND_TOOLTIP) {
        w->rect.x = clampv(m.rect.x, -65536, 65536);
        w->rect.y = clampv(m.rect.y, -65536, 65536);
        w->userPlaced = true;
    }
    c->windows[id] = std::move(owned);
    stack.push_back(w);
    place(w);
    sendConfigure(w, true);
}

void Server::onWindowDestroy(Client* c, Window* w)
{
    if (w->mapped && isShown(w)) makeGhost(w);
    uint32_t id = w->id;
    removeWindow(w);
    c->windows.erase(id);
}

void Server::onWindowLimits(Client* c, Window* w, const luma_window_limits& m)
{
    if (m.min_w < 0 || m.min_h < 0 || m.max_w < 0 || m.max_h < 0 || m.radius < 0)
        return fail(c, m.h.type, EINVAL, "negative limit");
    if (m.flags & ~kClientFlags) return fail(c, m.h.type, EINVAL, "unknown window flags");
    w->minW = m.min_w, w->minH = m.min_h, w->maxW = m.max_w, w->maxH = m.max_h;
    w->radius = m.radius > 256 ? 256 : m.radius;
    // Visibility has its own request; everything else may change.
    w->flags = (m.flags & ~LUMA_WF_HIDDEN) | (w->flags & LUMA_WF_HIDDEN);
    if (!(w->state & (LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN | LUMA_STATE_SNAPPED))) {
        Rect r = constrainSize(w, w->rect);
        if (r != w->rect) setRect(w, r, false);
    }
    markInfo(w);
    scheduleFrame();
}

void Server::onWindowState(Client* c, Window* w, const luma_window_state& m)
{
    const uint32_t allowed = LUMA_STATE_MINIMIZED | LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN |
                             LUMA_STATE_VISIBLE | LUMA_STATE_FOCUSED;
    if ((m.set | m.clear) & ~allowed) return fail(c, m.h.type, EINVAL, "state cannot be requested");
    if (m.set & m.clear) return fail(c, m.h.type, EINVAL, "state both set and cleared");
    if (m.clear & LUMA_STATE_VISIBLE) {
        w->flags |= LUMA_WF_HIDDEN;
        if (w->mapped) unmapWindow(w, true);
    }
    if (m.set & LUMA_STATE_VISIBLE) {
        w->flags &= ~LUMA_WF_HIDDEN;
        w->dismissed = false;
        if (!w->mapped && w->buffer) mapWindow(w);
    }
    if (isManaged(w)) {
        if (m.set & LUMA_STATE_FULLSCREEN) setFullscreen(w, true);
        if (m.clear & LUMA_STATE_FULLSCREEN) setFullscreen(w, false);
        if (m.set & LUMA_STATE_ZOOMED) setZoomed(w, true);
        if (m.clear & LUMA_STATE_ZOOMED) setZoomed(w, false);
        if (m.set & LUMA_STATE_MINIMIZED) setMinimized(w, true);
        if (m.clear & LUMA_STATE_MINIMIZED) setMinimized(w, false);
    }
    if (m.set & LUMA_STATE_FOCUSED) activate(w);
    if ((m.clear & LUMA_STATE_FOCUSED) && focus == w) {
        focus = nullptr;
        sendConfigure(w);
        focusBest();
        if (focus == w) setFocus(nullptr);
    }
}

void Server::onWindowGeometry(Client* c, Window* w, const luma_window_geometry& m)
{
    bool free = !isManaged(w);          // popups, tooltips and shell surfaces say where they are
    Rect r = w->rect;
    if (m.rect.w != LUMA_AUTO) r.w = m.rect.w;
    if (m.rect.h != LUMA_AUTO) r.h = m.rect.h;
    if (r.w <= 0 || r.h <= 0 || r.w > kMaxBufferSide || r.h > kMaxBufferSide)
        return fail(c, m.h.type, EINVAL, "bad window size");
    if (free) {
        if (m.rect.x != LUMA_AUTO) r.x = clampv(m.rect.x, -65536, 65536), w->userPlaced = true;
        if (m.rect.y != LUMA_AUTO) r.y = clampv(m.rect.y, -65536, 65536), w->userPlaced = true;
    } else if (w->state & (LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN | LUMA_STATE_SNAPPED)) {
        return;                         // the state decides the size
    }
    r = constrainSize(w, r);
    // A program may learn its actual client size only after the first frame.
    // Keep newly exposed content clear of the Dock without undoing a user drag.
    if (!free && !w->userPlaced) {
        if (r.w > w->rect.w && r.w <= workArea.w && r.right() > workArea.right())
            r.x = workArea.right() - r.w;
        if (r.h > w->rect.h && r.h <= workArea.h && r.bottom() > workArea.bottom())
            r.y = workArea.bottom() - r.h;
    }
    setRect(w, r, false);
    if (!w->userPlaced && (w->kind == LUMA_KIND_POPUP || w->kind == LUMA_KIND_TOOLTIP)) placePopup(w);
    if (isManaged(w)) keepReachable(w);
    sendConfigure(w);
}

void Server::onWindowDrag(Client* c, Window* w, const luma_window_drag& m)
{
    if (m.edges & ~15u) return fail(c, m.h.type, EINVAL, "bad edges");
    // Only while the press that the client refers to is still held; a late
    // request is a lost race, not an error.
    if (!buttons || lastPressClient != c || m.serial != lastPressSerial || !isManaged(w)) return;
    if (drag.mode != Interaction::None || dnd.active || locked) return;
    if (m.edges) {
        if (w->flags & LUMA_WF_RESIZABLE) startResize(w, m.edges);
    } else {
        startMove(w);
    }
}

void Server::onWindowMaterials(Client* c, Window* w, const luma_window_materials& m, size_t)
{
    std::vector<Material> list;
    for (uint32_t i = 0; i < m.count; i++) {
        const luma_material& it = m.items[i];
        if (!saneRect(it.rect) || it.radius < 0 || it.kind >= (uint32_t)design::kMaterialKinds)
            return fail(c, m.h.type, EINVAL, "bad material");
        if (it.kind == LUMA_MATERIAL_NONE || it.rect.w == 0 || it.rect.h == 0) continue;
        list.push_back(Material{Rect(it.rect), it.radius > 256 ? 256 : it.radius, it.kind});
    }
    // Relayout can resend the same geometry while only the foreground
    // changes (for instance, icons rising above a fixed dock).
    if (list.size() == w->materials.size()) {
        size_t k = 0;
        for (; k < list.size(); k++) {
            const Material& old = w->materials[k];
            if (old.kind != list[k].kind || old.radius != list[k].radius || old.rect != list[k].rect) break;
        }
        if (k == list.size()) return;
    }
    w->materials = std::move(list);
    compositor->dropCaches(w);
    compositor->damageWindow(w, Rect(0, 0, w->rect.w, w->rect.h));
    scheduleFrame();
}

void Server::onWindowInput(Client* c, Window* w, const luma_window_input& m, size_t)
{
    std::vector<Rect> list;
    for (uint32_t i = 0; i < m.count; i++) {
        if (!saneRect(m.rects[i])) return fail(c, m.h.type, EINVAL, "bad rectangle");
        list.push_back(Rect(m.rects[i]));
    }
    w->inputRects = std::move(list);
    pointerMoved();
}

void Server::onBufferCreate(Client* c, const luma_buffer_create& m, int fd)
{
    if (!m.buffer) return fail(c, m.h.type, EINVAL, "buffer id 0");
    if (c->buffers.count(m.buffer)) return fail(c, m.h.type, EEXIST, "buffer id in use");
    if (c->buffers.size() >= kMaxBuffers) return fail(c, m.h.type, ENOSPC, "too many buffers");
    if (m.width <= 0 || m.height <= 0 || m.width > kMaxBufferSide || m.height > kMaxBufferSide)
        return fail(c, m.h.type, EINVAL, "bad buffer size");
    if (m.stride < m.width * 4 || m.stride % 4 || m.stride > kMaxBufferSide * 4)
        return fail(c, m.h.type, EINVAL, "bad stride");
    size_t bytes = (size_t)m.stride * (size_t)m.height;         // at most 2^30
    if (bytes > kMaxClientBytes || c->mappedBytes + bytes > kMaxClientBytes)
        return fail(c, m.h.type, ENOMEM, "pixel memory limit reached");
    auto b = std::make_unique<Buffer>();
    if (!mapShared(fd, bytes, &b->map))
        return fail(c, m.h.type, EINVAL, "shared memory is missing or smaller than the buffer");
    b->id = m.buffer;
    b->w = m.width;
    b->h = m.height;
    b->stride = m.stride / 4;
    b->opaque = m.opaque != 0;
    c->mappedBytes += bytes;
    c->buffers[m.buffer] = std::move(b);
}

void Server::releaseBuffer(Client* c, Buffer* b)
{
    if (!b) return;
    b->window = nullptr;
    luma_buffer m{};
    m.buffer = b->id;
    sendMsg(c, m, LUMA_BUFFER_RELEASE, 0);
}

void Server::destroyBuffer(Client* c, Buffer* b)
{
    if (b->window) {
        Window* w = b->window;
        compositor->damageWindow(w, Rect(0, 0, w->rect.w, w->rect.h));
        w->buffer = nullptr;            // nothing left to show
        scheduleFrame();
    }
    if (dnd.icon == b) dnd.icon = nullptr, scheduleFrame();
    c->mappedBytes -= b->map.size;
    unmapShared(b->map);
    c->buffers.erase(b->id);
}

void Server::onBufferDestroy(Client* c, const luma_buffer& m)
{
    auto it = c->buffers.find(m.buffer);
    if (it == c->buffers.end()) return fail(c, m.h.type, ENOENT, "no such buffer");
    destroyBuffer(c, it->second.get());
}

void Server::onCommit(Client* c, Window* w, const luma_commit& m, size_t)
{
    auto it = c->buffers.find(m.buffer);
    if (it == c->buffers.end()) return fail(c, m.h.type, ENOENT, "no such buffer");
    Buffer* b = it->second.get();
    if (b->window && b->window != w) return fail(c, m.h.type, EBUSY, "buffer is shown in another window");
    if (dnd.icon == b) return fail(c, m.h.type, EBUSY, "buffer is the drag icon");
    if (m.flags & ~(uint32_t)LUMA_COMMIT_FRAME) return fail(c, m.h.type, EINVAL, "unknown commit flags");
    if (m.serial > w->cfgSerial) return fail(c, m.h.type, EINVAL, "serial was never sent");

    Buffer* old = w->buffer;
    bool first = !old;
    if (old && old != b) releaseBuffer(c, old);
    w->buffer = b;
    b->window = w;
    if (m.serial > w->ackSerial) w->ackSerial = m.serial;

    // The window takes the size of the buffer once the client has caught up
    // with the newest size we asked for; until then our rectangle stands and
    // the picture is clipped or extended.
    // A newer size that is still waiting to be sent counts as not caught up.
    bool caught = !w->cfgPending &&
                  (w->ackSerial >= w->sizeSerial || (b->w == w->cfgRect.w && b->h == w->cfgRect.h));
    Rect before = w->rect;
    if (caught && (b->w != w->rect.w || b->h != w->rect.h)) {
        Rect r(w->rect.x, w->rect.y, b->w, b->h);
        if (w->resizeEdges & LUMA_EDGE_LEFT) r.x = w->rect.right() - b->w;
        if (w->resizeEdges & LUMA_EDGE_TOP) r.y = w->rect.bottom() - b->h;
        w->rect = r;
        if (!w->userPlaced && (w->kind == LUMA_KIND_POPUP || w->kind == LUMA_KIND_TOOLTIP))
            placePopup(w);
        if (w->kind == LUMA_KIND_DIALOG && !w->everShown && !w->userPlaced) place(w);
        markInfo(w);
    }
    bool resized = first || before != w->rect || (old && (old->w != b->w || old->h != b->h));
    if (resized || !m.count) {
        compositor->damageWindow(w, Rect(0, 0, w->rect.w > b->w ? w->rect.w : b->w,
                                         w->rect.h > b->h ? w->rect.h : b->h));
    } else {
        for (uint32_t i = 0; i < m.count; i++) {
            // 64-bit so that hostile coordinates cannot overflow.
            int64_t x0 = m.damage[i].x, y0 = m.damage[i].y;
            int64_t x1 = x0 + m.damage[i].w, y1 = y0 + m.damage[i].h;
            x0 = clampv<int64_t>(x0, 0, b->w), x1 = clampv<int64_t>(x1, 0, b->w);
            y0 = clampv<int64_t>(y0, 0, b->h), y1 = clampv<int64_t>(y1, 0, b->h);
            if (x1 > x0 && y1 > y0)
                compositor->damageWindow(w, Rect((int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0)));
        }
    }
    if (m.flags & LUMA_COMMIT_FRAME) w->frameWanted = true;
    if (!w->mapped && !(w->flags & LUMA_WF_HIDDEN) && !w->dismissed) mapWindow(w);
    if (w->cfgPending && w->ackSerial >= w->sizeSerial) sendConfigure(w);
    scheduleFrame();
}

}  // namespace ws
