// Client connections: non-blocking sockets, bounded queues, strict decoding.
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <base/system.h>

#include "server.h"

#ifndef SCM_MAX_FD
#define SCM_MAX_FD 16             // Linux (native tests) does not name its limit
#endif

namespace ws {

namespace {
enum : uint8_t { Exact, Rects, Materials, Text, OpenPayload };
enum : uint8_t { NoWindow, NeedWindow };
struct Spec {
    uint16_t type;
    uint16_t fixed;
    uint8_t tail, window;
    uint32_t right;
    bool takesFd;
};
const Spec kSpecs[] = {
    {LUMA_HELLO, sizeof(luma_hello), Exact, NoWindow, 0, false},
    {LUMA_WINDOW_CREATE, sizeof(luma_window_create), Exact, NoWindow, 0, false},
    {LUMA_WINDOW_DESTROY, sizeof(luma_header), Exact, NeedWindow, 0, false},
    {LUMA_WINDOW_TITLE, sizeof(luma_window_title), Exact, NeedWindow, 0, false},
    {LUMA_WINDOW_LIMITS, sizeof(luma_window_limits), Exact, NeedWindow, 0, false},
    {LUMA_WINDOW_STATE, sizeof(luma_window_state), Exact, NeedWindow, 0, false},
    {LUMA_WINDOW_GEOMETRY, sizeof(luma_window_geometry), Exact, NeedWindow, 0, false},
    {LUMA_WINDOW_DRAG, sizeof(luma_window_drag), Exact, NeedWindow, 0, false},
    {LUMA_WINDOW_MATERIALS, sizeof(luma_window_materials), Materials, NeedWindow, 0, false},
    {LUMA_WINDOW_INPUT, sizeof(luma_window_input), Rects, NeedWindow, 0, false},
    {LUMA_BUFFER_CREATE, sizeof(luma_buffer_create), Exact, NoWindow, 0, true},
    {LUMA_BUFFER_DESTROY, sizeof(luma_buffer), Exact, NoWindow, 0, false},
    {LUMA_COMMIT, sizeof(luma_commit), Rects, NeedWindow, 0, false},
    {LUMA_SET_CURSOR, sizeof(luma_value), Exact, NeedWindow, 0, false},
    {LUMA_SET_MENU, sizeof(luma_text), Text, NoWindow, 0, false},
    {LUMA_CLIPBOARD_SET, sizeof(luma_data), Exact, NoWindow, 0, true},
    {LUMA_CLIPBOARD_GET, sizeof(luma_clipboard_get), Exact, NoWindow, 0, false},
    {LUMA_DRAG_START, sizeof(luma_data), Exact, NeedWindow, 0, true},
    {LUMA_DRAG_STATUS, sizeof(luma_value), Exact, NeedWindow, 0, false},
    {LUMA_DRAG_FINISH, sizeof(luma_value), Exact, NeedWindow, 0, false},
    {LUMA_APP_OPEN, sizeof(luma_app_open), OpenPayload, NoWindow, 0, false},
    {LUMA_APP_BADGE, sizeof(luma_text), Text, NoWindow, 0, false},
    {LUMA_IDLE_INHIBIT, sizeof(luma_value), Exact, NoWindow, 0, false},
    {LUMA_PONG, sizeof(luma_header), Exact, NoWindow, 0, false},
    {LUMA_SHELL_SUBSCRIBE, sizeof(luma_header), Exact, NoWindow, LUMA_RIGHT_SHELL, false},
    {LUMA_SHELL_WINDOW, sizeof(luma_shell_window), Exact, NoWindow, LUMA_RIGHT_SHELL, false},
    {LUMA_SHELL_APP, sizeof(luma_shell_app), Exact, NoWindow, LUMA_RIGHT_SHELL, false},
    {LUMA_SHELL_MENU_ACTION, sizeof(luma_shell_menu_action), Exact, NoWindow, LUMA_RIGHT_SHELL, false},
    {LUMA_SHELL_RESERVE, sizeof(luma_shell_reserve), Exact, NeedWindow, LUMA_RIGHT_SHELL, false},
    {LUMA_SHELL_HOTKEY, sizeof(luma_shell_hotkey), Exact, NoWindow, LUMA_RIGHT_SHELL, false},
    {LUMA_SHELL_ICON_RECT, sizeof(luma_shell_icon_rect), Exact, NoWindow, LUMA_RIGHT_SHELL, false},
    {LUMA_SHELL_WORKSPACE, sizeof(luma_workspace), Exact, NoWindow, LUMA_RIGHT_SHELL, false},
    {LUMA_SHELL_OVERVIEW, sizeof(luma_value), Exact, NoWindow, LUMA_RIGHT_SHELL, false},
    {LUMA_SHELL_LAYOUT, sizeof(luma_layout), Exact, NoWindow, LUMA_RIGHT_SHELL, false},
    {LUMA_SHELL_LOCK, sizeof(luma_value), Exact, NoWindow, LUMA_RIGHT_LOCK, false},
    {LUMA_SHELL_CAPTURE, sizeof(luma_shell_capture), Exact, NoWindow, LUMA_RIGHT_CAPTURE, false},
};

const Spec* specOf(uint16_t type)
{
    for (const Spec& s : kSpecs)
        if (s.type == type) return &s;
    return nullptr;
}

void setNonBlocking(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
}
}  // namespace

Client* Server::adoptClient(int fd)
{
    if (clients.size() >= kMaxClients) {
        close(fd);
        return nullptr;
    }
    setNonBlocking(fd);
    auto c = std::make_unique<Client>();
    c->fd = fd;
    c->id = nextClientId++;
    c->lastHeard = now();
    struct ucred cred {};
    socklen_t len = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0 && len == sizeof(cred)) {
        c->pid = cred.pid;
        c->uid = cred.uid;
    }
    clients.push_back(std::move(c));
    return clients.back().get();
}

void Server::acceptClients()
{
    for (int i = 0; i < 16; i++) {
        int fd = accept(listenFd, nullptr, nullptr);
        if (fd < 0) return;
        if (!adoptClient(fd)) base::logError("too many clients, connection refused");
    }
}

void Server::flushClient(Client* c)
{
    while (c->fd >= 0 && c->outHead < c->out.size()) {
        OutMessage& m = c->out[c->outHead];
        struct iovec iov = {m.data.data(), m.data.size()};
        struct msghdr msg {};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))];
        if (m.fd >= 0) {
            memset(control, 0, sizeof(control));
            msg.msg_control = control;
            msg.msg_controllen = sizeof(control);
            struct cmsghdr* cm = CMSG_FIRSTHDR(&msg);
            cm->cmsg_level = SOL_SOCKET;
            cm->cmsg_type = SCM_RIGHTS;
            cm->cmsg_len = CMSG_LEN(sizeof(int));
            memcpy(CMSG_DATA(cm), &m.fd, sizeof(int));
        }
        ssize_t n = sendmsg(c->fd, &msg, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) return;
            dropClient(c);              // gone
            return;
        }
        if (m.fd >= 0) close(m.fd);
        m.fd = -1;
        c->outBytes -= m.data.size();
        c->outHead++;
    }
    if (c->outHead == c->out.size()) {
        c->out.clear();
        c->outHead = 0;
    }
}

void Server::send(Client* c, const void* msg, size_t size, int fd)
{
    if (!c || c->fd < 0 || (c->dead && ((const luma_header*)msg)->type != LUMA_ERROR)) {
        if (fd >= 0) close(fd);
        return;
    }
    // A client that does not read its events is not worth unbounded memory.
    if (c->out.size() - c->outHead >= kMaxOutMessages || c->outBytes + size > kMaxOutBytes) {
        if (fd >= 0) close(fd);
        if (!c->dead) {
            base::logError("client %u (%s) does not read its events, disconnecting", c->id,
                           c->appId.c_str());
            dropClient(c);
        }
        return;
    }
    OutMessage m;
    m.data.assign((const uint8_t*)msg, (const uint8_t*)msg + size);
    m.fd = fd;
    c->outBytes += size;
    c->out.push_back(std::move(m));
    flushClient(c);
}

void Server::sendValue(Client* c, uint16_t type, uint32_t window, uint32_t value)
{
    luma_value m{};
    m.value = value;
    sendMsg(c, m, type, window);
}

void Server::fail(Client* c, uint16_t request, int code, const char* text)
{
    if (c->dead) return;
    luma_error m{};
    m.request = request;
    m.code = (uint32_t)code;
    setField(m.text, sizeof(m.text), text);
    base::logError("client %u (%s): request %u: %s", c->id, c->appId.c_str(), request, text);
    c->dead = true;                     // send() still lets the error through
    sendMsg(c, m, LUMA_ERROR, 0);
}

void Server::dropClient(Client* c)
{
    c->dead = true;
}

Client* Server::clientById(uint32_t id)
{
    for (auto& c : clients)
        if (c->id == id && !c->dead) return c.get();
    return nullptr;
}

Window* Server::windowByGid(uint32_t gid)
{
    for (Window* w : stack)
        if (w->gid == gid) return w;
    return nullptr;
}

void Server::readClient(Client* c)
{
    alignas(8) static uint8_t buf[LUMA_MAX_MESSAGE + 8];
    for (int round = 0; round < kMaxReadsPerRound && !c->dead; round++) {
        struct iovec iov = {buf, sizeof(buf)};
        alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int) * SCM_MAX_FD)];
        struct msghdr msg {};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        ssize_t n = recvmsg(c->fd, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK) dropClient(c);
            return;
        }
        // Collect every descriptor first so that none leaks on an error path.
        int fd = -1, extra = 0;
        for (struct cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
            if (cm->cmsg_level != SOL_SOCKET || cm->cmsg_type != SCM_RIGHTS) continue;
            size_t count = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t i = 0; i < count; i++) {
                int got;
                memcpy(&got, CMSG_DATA(cm) + i * sizeof(int), sizeof(int));
                if (fd < 0) fd = got;
                else close(got), extra++;
            }
        }
        if (n == 0) {                   // orderly shutdown
            if (fd >= 0) close(fd);
            dropClient(c);
            return;
        }
        c->lastHeard = now();
        if (!c->responding) {
            c->responding = true;
            markApp(c);
        }
        c->pingOut = false;
        if ((msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) || (size_t)n > LUMA_MAX_MESSAGE || extra) {
            if (fd >= 0) close(fd);
            fail(c, 0, EMSGSIZE, "message too large or too many descriptors");
            return;
        }
        dispatch(c, buf, (size_t)n, fd);
    }
}

void Server::dispatch(Client* c, const uint8_t* data, size_t size, int fd)
{
    struct FdGuard {                    // handlers take it by setting fd = -1
        int& fd;
        ~FdGuard() { if (fd >= 0) close(fd); }
    } guard{fd};

    if (size < sizeof(luma_header)) return fail(c, 0, EINVAL, "short message");
    const luma_header& h = *(const luma_header*)data;
    const Spec* spec = specOf(h.type);
    if (!spec) return fail(c, h.type, ENOSYS, "unknown request");
    if (h.reserved) return fail(c, h.type, EINVAL, "reserved field is not zero");
    if (size < spec->fixed) return fail(c, h.type, EINVAL, "message too short");
    if (!c->hello && h.type != LUMA_HELLO) return fail(c, h.type, EPROTO, "LUMA_HELLO must come first");
    if (c->hello && h.type == LUMA_HELLO) return fail(c, h.type, EPROTO, "second LUMA_HELLO");
    if (spec->right && (c->rights & spec->right) != spec->right)
        return fail(c, h.type, EPERM, "not permitted");
    if (spec->takesFd && fd < 0) return fail(c, h.type, EBADF, "descriptor missing");

    // The variable part must match the count exactly: no slack, no overflow.
    size_t tail = size - spec->fixed, want = 0;
    switch (spec->tail) {
    case Exact: break;
    case Rects: {
        uint32_t count = h.type == LUMA_COMMIT ? ((const luma_commit*)data)->count
                                               : ((const luma_window_input*)data)->count;
        if (count > LUMA_MAX_RECTS) return fail(c, h.type, EINVAL, "too many rectangles");
        want = count * sizeof(luma_rect);
        break;
    }
    case Materials: {
        uint32_t count = ((const luma_window_materials*)data)->count;
        if (count > LUMA_MAX_RECTS) return fail(c, h.type, EINVAL, "too many materials");
        want = count * sizeof(luma_material);
        break;
    }
    case Text: {
        uint32_t length = ((const luma_text*)data)->length;
        if (length > LUMA_MAX_MESSAGE) return fail(c, h.type, EINVAL, "bad length");
        want = length;
        break;
    }
    case OpenPayload: {
        uint32_t length = ((const luma_app_open*)data)->length;
        if (length > LUMA_MAX_MESSAGE) return fail(c, h.type, EINVAL, "bad length");
        want = length;
        break;
    }
    }
    if (tail != want) return fail(c, h.type, EINVAL, "size does not match the content");

    Window* w = nullptr;
    if (spec->window == NeedWindow) {
        auto it = c->windows.find(h.window);
        if (it == c->windows.end()) return fail(c, h.type, ENOENT, "no such window");
        w = it->second.get();
    }

    switch (h.type) {
    case LUMA_HELLO: onHello(c, *(const luma_hello*)data); break;
    case LUMA_WINDOW_CREATE: onWindowCreate(c, *(const luma_window_create*)data); break;
    case LUMA_WINDOW_DESTROY: onWindowDestroy(c, w); break;
    case LUMA_WINDOW_TITLE:
        w->title = fieldString(((const luma_window_title*)data)->title, 128);
        markInfo(w);
        break;
    case LUMA_WINDOW_LIMITS: onWindowLimits(c, w, *(const luma_window_limits*)data); break;
    case LUMA_WINDOW_STATE: onWindowState(c, w, *(const luma_window_state*)data); break;
    case LUMA_WINDOW_GEOMETRY: onWindowGeometry(c, w, *(const luma_window_geometry*)data); break;
    case LUMA_WINDOW_DRAG: onWindowDrag(c, w, *(const luma_window_drag*)data); break;
    case LUMA_WINDOW_MATERIALS:
        onWindowMaterials(c, w, *(const luma_window_materials*)data, size);
        break;
    case LUMA_WINDOW_INPUT: onWindowInput(c, w, *(const luma_window_input*)data, size); break;
    case LUMA_BUFFER_CREATE:
        onBufferCreate(c, *(const luma_buffer_create*)data, fd);
        break;
    case LUMA_BUFFER_DESTROY: onBufferDestroy(c, *(const luma_buffer*)data); break;
    case LUMA_COMMIT: onCommit(c, w, *(const luma_commit*)data, size); break;
    case LUMA_SET_CURSOR: {
        uint32_t v = ((const luma_value*)data)->value;
        if (v >= LUMA_CURSOR_COUNT) return fail(c, h.type, EINVAL, "unknown cursor");
        w->cursor = v;
        updateCursor();
        break;
    }
    case LUMA_SET_MENU: onSetMenu(c, *(const luma_text*)data); break;
    case LUMA_CLIPBOARD_SET:
        onClipboardSet(c, *(const luma_data*)data, fd);
        break;
    case LUMA_CLIPBOARD_GET: onClipboardGet(c, *(const luma_clipboard_get*)data); break;
    case LUMA_DRAG_START: onDragStart(c, w, *(const luma_data*)data, fd); break;
    case LUMA_DRAG_STATUS: onDragStatus(c, w, ((const luma_value*)data)->value); break;
    case LUMA_DRAG_FINISH: onDragFinish(c, w, ((const luma_value*)data)->value); break;
    case LUMA_APP_OPEN: onAppOpen(c, *(const luma_app_open*)data, size); break;
    case LUMA_APP_BADGE: onBadge(c, *(const luma_text*)data); break;
    case LUMA_IDLE_INHIBIT: c->idleInhibit = ((const luma_value*)data)->value != 0; break;
    case LUMA_PONG: break;              // any message already counts as a sign of life
    default: onShell(c, h.type, data, size); break;
    }
}

void Server::reapClients()
{
    for (size_t i = 0; i < clients.size();) {
        Client* c = clients[i].get();
        if (!c->dead) {
            i++;
            continue;
        }
        flushClient(c);                 // the LUMA_ERROR, if the socket takes it
        dndClientGone(c);
        while (!c->windows.empty()) {
            Window* w = c->windows.begin()->second.get();
            removeWindow(w);
            c->windows.erase(c->windows.begin());
        }
        for (auto& b : c->buffers) unmapShared(b.second->map);
        c->buffers.clear();
        for (size_t k = 0; k < hotkeys.size();)
            if (hotkeys[k].client == c) hotkeys.erase(hotkeys.begin() + (long)k);
            else k++;
        if (lastPressClient == c) lastPressClient = nullptr;
        if (activeClient == c) activeClient = nullptr;
        for (size_t k = c->outHead; k < c->out.size(); k++)
            if (c->out[k].fd >= 0) close(c->out[k].fd);
        if (c->fd >= 0) close(c->fd);
        c->fd = -1;
        bool wasApp = c->appInfoSent;
        uint32_t id = c->id;
        bool shellUser = c->hello && (c->rights & LUMA_RIGHT_SHELL) && c->uid != 0;
        clients.erase(clients.begin() + (long)i);
        if (wasApp) {
            luma_header gone{LUMA_INFO_APP_GONE, 0, id};
            broadcastShell(&gone, sizeof(gone));
        }
        // The session's shell left: back to the machine-wide settings.
        if (shellUser && !prefsHome.empty()) {
            openPrefs("");
            loadSettings(false);
        }
        scheduleFrame();
    }
}

}  // namespace ws
