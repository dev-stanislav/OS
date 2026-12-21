// Requests of trusted components (desktop shell, login window, screenshot
// tool) and the information kept up to date for them.
#include <algorithm>
#include <errno.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

#include <minios/input.h>

#include <base/system.h>

#include "compositor.h"
#include "server.h"

namespace ws {

void Server::broadcastShell(const void* msg, size_t size)
{
    for (auto& c : clients)
        if (c->subscribed && !c->dead) send(c.get(), msg, size);
}

bool Server::wantsInfo(const Window* w) const
{
    return w->mapped && w->buffer && isManaged(w);
}

void Server::sendWindowInfo(Client* to, Window* w, uint32_t order)
{
    luma_info_window m{};
    m.client = w->client->id;
    m.pid = w->client->pid;
    m.kind = w->kind;
    m.state = stateBits(w);
    m.flags = w->flags;
    m.workspace = w->workspace;
    m.rect = w->rect.luma();
    m.order = order;
    setField(m.title, sizeof(m.title), w->title);
    sendMsg(to, m, LUMA_INFO_WINDOW, w->gid);
}

void Server::sendAppInfo(Client* to, Client* app)
{
    luma_info_app m{};
    m.pid = app->pid;
    m.uid = app->uid;
    m.active = activeClient == app;
    m.responding = app->responding;
    setField(m.app_id, sizeof(m.app_id), app->appId);
    setField(m.app_name, sizeof(m.app_name), app->appName);
    setField(m.badge, sizeof(m.badge), app->badge);
    sendMsg(to, m, LUMA_INFO_APP, app->id);
}

void Server::sendMenu(Client* to, Client* app)
{
    std::vector<uint8_t> buf(sizeof(luma_info_menu) + app->menu.size());
    luma_info_menu* m = (luma_info_menu*)buf.data();
    m->h = luma_header{LUMA_INFO_MENU, 0, app->id};
    m->length = (uint32_t)app->menu.size();
    memcpy(m->text, app->menu.data(), app->menu.size());
    send(to, buf.data(), buf.size());
}

void Server::sendWorkspace(Client* only)
{
    luma_workspace m{};
    m.h.type = LUMA_INFO_WORKSPACE;
    m.current = workspace;
    m.count = workspaceCount;
    if (only) send(only, &m, sizeof(m));
    else broadcastShell(&m, sizeof(m));
}

void Server::subscribe(Client* c)
{
    c->subscribed = true;
    sendWorkspace(c);
    sendLayout(c);
    for (auto& app : clients) {
        if (!app->isApp() || app->dead) continue;
        sendAppInfo(c, app.get());
        app->appInfoSent = true;
        if (!app->menu.empty()) sendMenu(c, app.get());
    }
    uint32_t order = 0;
    for (size_t i = stack.size(); i-- > 0;) {
        Window* w = stack[i];
        if (!wantsInfo(w)) continue;
        sendWindowInfo(c, w, order++);
        w->infoSent = true;
    }
}

void Server::flushInfo()
{
    if (!infoDirty) return;
    infoDirty = false;
    uint32_t order = 0;
    for (size_t i = stack.size(); i-- > 0;) {
        Window* w = stack[i];
        bool wants = wantsInfo(w);
        uint32_t rank = wants ? order++ : ~0u;
        if (wants && orderDirty && rank != w->infoOrder) w->infoDirty = true;
        if (!w->infoDirty) continue;
        // A window in the hand changes every few milliseconds: report it when it lands.
        if (drag.win == w && drag.mode != Interaction::None) {
            infoDirty = true;
            continue;
        }
        w->infoDirty = false;
        if (wants) {
            w->infoOrder = rank;
            w->infoSent = true;
            for (auto& c : clients)
                if (c->subscribed && !c->dead) sendWindowInfo(c.get(), w, rank);
        } else if (w->infoSent) {
            w->infoSent = false;
            luma_header gone{LUMA_INFO_WINDOW_GONE, 0, w->gid};
            broadcastShell(&gone, sizeof(gone));
        }
    }
    orderDirty = false;
    for (auto& app : clients) {
        if (!app->appInfoDirty) continue;
        app->appInfoDirty = false;
        if (!app->isApp() || app->dead) continue;
        app->appInfoSent = true;
        for (auto& c : clients)
            if (c->subscribed && !c->dead) sendAppInfo(c.get(), app.get());
    }
}

void Server::onSetMenu(Client* c, const luma_text& m)
{
    if (m.length > kMaxMenuBytes) return fail(c, m.h.type, E2BIG, "menu too large");
    if (!utf8Ok(m.text, m.length)) return fail(c, m.h.type, EILSEQ, "menu is not UTF-8");
    c->menu.assign(m.text, m.length);
    for (auto& s : clients)
        if (s->subscribed && !s->dead && c->isApp()) sendMenu(s.get(), c);
}

void Server::onBadge(Client* c, const luma_text& m)
{
    std::string text(m.text, std::min<size_t>(m.length, 31));  // luma_info_app::badge
    while (!text.empty() && !utf8Ok(text.data(), text.size())) text.pop_back();
    for (char& ch : text)
        if ((unsigned char)ch < 0x20) ch = ' ';
    if (text == c->badge) return;
    c->badge = text;
    markApp(c);
}

void Server::activateApp(Client* app)
{
    // Windows hidden with the application come back first.
    Window* top = nullptr;
    for (size_t i = 0; i < stack.size(); i++) {
        Window* w = stack[i];
        if (w->client != app || !isManaged(w) || !w->mapped) continue;
        if (w->hiddenWithApp) {
            w->hiddenWithApp = false;
            setMinimized(w, false);
        }
    }
    for (size_t i = stack.size(); i-- > 0 && !top;) {
        Window* w = stack[i];
        if (w->client == app && isManaged(w) && w->mapped && !w->parent &&
            !(w->state & LUMA_STATE_MINIMIZED))
            top = w;
    }
    if (!top)                           // everything minimised: bring back the newest
        for (size_t i = stack.size(); i-- > 0 && !top;)
            if (stack[i]->client == app && isManaged(stack[i]) && stack[i]->mapped) top = stack[i];
    if (top) activate(top);
}

void Server::onAppOpen(Client* c, const luma_app_open& m, size_t size)
{
    std::string id = fieldString(m.app_id, sizeof(m.app_id));
    Client* target = nullptr;
    for (auto& o : clients)
        if (o->isApp() && !o->dead && o->appId == id && !id.empty()) target = o.get();
    if (target) {
        std::vector<uint8_t> buf((const uint8_t*)&m, (const uint8_t*)&m + size);
        luma_app_open* fwd = (luma_app_open*)buf.data();
        fwd->h = luma_header{LUMA_OPEN, 0, 0};
        send(target, buf.data(), buf.size());
        activateApp(target);
    }
    sendValue(c, LUMA_OPEN_RESULT, 0, target ? 1 : 0);
}

void Server::setLocked(bool on, Client*)
{
    if (locked == on) return;
    if (on) {
        // Nothing of the session may stay in anybody's hands.
        if (drag.mode != Interaction::None) endDrag(true);
        dndEnd(0);
        switcherEnd(false);
        if (overviewMode != LUMA_OVERVIEW_OFF) setOverview(LUMA_OVERVIEW_OFF);
        dismissPopups(nullptr);
        if (hover) sendPointer(hover, LUMA_POINTER_LEAVE, 0, 0, 0);
        hover = grab = nullptr;
        for (auto& g : ghosts) freeSurface(g->image);
        ghosts.clear();
    }
    locked = on;
    repeatCode = 0;
    Window* old = focus;
    focus = nullptr;
    if (old) sendConfigure(old), markInfo(old);
    focusBest();
    compositor->damageAll();
    pointerMoved();
    info("screen %s", on ? "locked" : "unlocked");
}

void Server::capture(Client* c, const luma_shell_capture& m)
{
    luma_captured r{};
    Surface shot{};
    if (m.h.window == 0) {
        compositor->frame(now());       // what is on screen right now
        compositor->copyScreen(shot, m.include_cursor != 0);
    } else if (Window* w = windowByGid(m.h.window)) {
        // Not while locked, and never something that is not on show.
        if (w->buffer && w->mapped && (!locked || rootOf(w)->kind == LUMA_KIND_LOCK))
            shot = compositor->snapshot(w);
    }
    int fd = -1;
    if (shot.pixels) {
        Rect all(0, 0, shot.width, shot.height), want = all;
        if (m.rect.w > 0 && m.rect.h > 0 && m.rect.w <= 65536 && m.rect.h <= 65536 &&
            m.rect.x > -65536 && m.rect.x < 65536 && m.rect.y > -65536 && m.rect.y < 65536)
            want = Rect(m.rect).intersect(all);
        if (!want.empty()) {
            size_t bytes = (size_t)want.w * want.h * 4;
            fd = createShm("luma-capture", bytes);
            void* p = fd >= 0 ? mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
            if (p != MAP_FAILED) {
                for (int y = 0; y < want.h; y++) {
                    uint32_t* d = (uint32_t*)p + (size_t)y * want.w;
                    memcpy(d, rowOf(shot, want.y + y) + want.x, (size_t)want.w * 4);
                    if (shot.opaque)
                        for (int x = 0; x < want.w; x++) d[x] |= 0xff000000u;
                }
                munmap(p, bytes);
                r.width = want.w;
                r.height = want.h;
            } else if (fd >= 0) {
                close(fd);
                fd = -1;
            }
        }
        freeSurface(shot);
    }
    sendMsg(c, r, LUMA_CAPTURED, m.h.window, fd);
}

void Server::onShell(Client* c, uint16_t type, const uint8_t* data, size_t)
{
    switch (type) {
    case LUMA_SHELL_SUBSCRIBE: subscribe(c); break;
    case LUMA_SHELL_WINDOW: {
        const luma_shell_window& m = *(const luma_shell_window*)data;
        Window* w = windowByGid(m.h.window);
        if (!w) return;                 // closed meanwhile
        switch (m.action) {
        case LUMA_ACT_FOCUS: activate(w); break;
        case LUMA_ACT_MINIMIZE: setMinimized(w, true); break;
        case LUMA_ACT_RESTORE:
            setMinimized(w, false);
            activate(w);
            break;
        case LUMA_ACT_CLOSE: closeRequest(w); break;
        case LUMA_ACT_ZOOM: setZoomed(w, !(w->state & LUMA_STATE_ZOOMED)); break;
        case LUMA_ACT_WORKSPACE: moveToWorkspace(w, m.value); break;
        default: return fail(c, type, EINVAL, "unknown window action");
        }
        break;
    }
    case LUMA_SHELL_APP: {
        const luma_shell_app& m = *(const luma_shell_app*)data;
        Client* app = clientById(m.h.window);
        if (!app) return;
        switch (m.action) {
        case LUMA_APP_ACTIVATE: activateApp(app); break;
        case LUMA_APP_HIDE:
            for (size_t i = stack.size(); i-- > 0;) {
                Window* w = i < stack.size() ? stack[i] : nullptr;
                if (!w || w->client != app || !isManaged(w) || w->parent || !w->mapped) continue;
                if (w->state & LUMA_STATE_MINIMIZED) continue;
                uint32_t keep = w->flags;
                w->flags |= LUMA_WF_MINIMIZABLE;        // hiding is not the window's choice
                setMinimized(w, true);
                w->flags = keep;
                w->hiddenWithApp = true;
            }
            break;
        case LUMA_APP_QUIT: {
            luma_header h{LUMA_QUIT, 0, 0};
            send(app, &h, sizeof(h));
            break;
        }
        case LUMA_APP_KILL:
            // Never ourselves, never init; the connection is cut in any case.
            if (app->pid > 1 && app->pid != getpid()) kill(app->pid, SIGKILL);
            dropClient(app);
            break;
        default: return fail(c, type, EINVAL, "unknown application action");
        }
        break;
    }
    case LUMA_SHELL_MENU_ACTION: {
        const luma_shell_menu_action& m = *(const luma_shell_menu_action*)data;
        Client* app = clientById(m.h.window);
        if (!app) return;
        if (m.item) {
            sendValue(app, LUMA_MENU_ACTION, 0, m.item);
        } else {
            luma_header h{LUMA_MENU_OPENING, 0, 0};
            send(app, &h, sizeof(h));
        }
        break;
    }
    case LUMA_SHELL_RESERVE: {
        const luma_shell_reserve& m = *(const luma_shell_reserve*)data;
        Window* w = c->windows.find(m.h.window)->second.get();  // dispatch() checked it
        if (m.edge != LUMA_EDGE_LEFT && m.edge != LUMA_EDGE_RIGHT && m.edge != LUMA_EDGE_TOP &&
            m.edge != LUMA_EDGE_BOTTOM)
            return fail(c, type, EINVAL, "one edge expected");
        if (m.size < 0 || m.size > 16384) return fail(c, type, EINVAL, "bad size");
        for (size_t i = 0; i < reserves.size();)
            if (reserves[i].win == w) reserves.erase(reserves.begin() + (long)i);
            else i++;
        if (m.size) reserves.push_back(Reserve{w, m.edge, m.size});
        updateWorkArea();
        break;
    }
    case LUMA_SHELL_HOTKEY: {
        const luma_shell_hotkey& m = *(const luma_shell_hotkey*)data;
        const uint32_t allowed = LUMA_MOD_SHIFT | LUMA_MOD_CTRL | LUMA_MOD_ALT | LUMA_MOD_SUPER;
        if (m.code > KEY_CODE_MAX || (m.mods & ~allowed)) return fail(c, type, EINVAL, "bad hotkey");
        for (size_t i = 0; i < hotkeys.size();)
            if (hotkeys[i].client == c && hotkeys[i].id == m.id) hotkeys.erase(hotkeys.begin() + (long)i);
            else i++;
        if (!m.code) break;             // code 0 removes the id
        if (hotkeys.size() >= kMaxHotkeys) return fail(c, type, ENOSPC, "too many hotkeys");
        hotkeys.push_back(Hotkey{c, m.id, m.code, m.mods});
        break;
    }
    case LUMA_SHELL_ICON_RECT: {
        const luma_shell_icon_rect& m = *(const luma_shell_icon_rect*)data;
        Window* w = windowByGid(m.h.window);
        if (!w) return;
        w->hasIconRect = m.rect.w > 0 && m.rect.h > 0 && m.rect.w <= 4096 && m.rect.h <= 4096 &&
                         m.rect.x > -65536 && m.rect.x < 65536 && m.rect.y > -65536 && m.rect.y < 65536;
        if (w->hasIconRect) w->iconRect = Rect(m.rect);
        break;
    }
    case LUMA_SHELL_WORKSPACE: {
        const luma_workspace& m = *(const luma_workspace*)data;
        if (m.count) {
            uint32_t count = clampv<uint32_t>(m.count, 1, 16);
            if (count != workspaceCount) {
                workspaceCount = count;
                for (Window* w : stack)
                    if (w->workspace >= count) {
                        w->workspace = count - 1;
                        sendConfigure(w);
                        markInfo(w);
                    }
                if (workspace >= count) setWorkspace(count - 1, false);
                sendWorkspace();
                scheduleFrame();
            }
        }
        setWorkspace(m.current);
        break;
    }
    case LUMA_SHELL_OVERVIEW: {
        uint32_t v = ((const luma_value*)data)->value;
        if (v > LUMA_OVERVIEW_DESKTOP) return fail(c, type, EINVAL, "unknown overview mode");
        if (!locked) setOverview(v);
        break;
    }
    case LUMA_SHELL_LAYOUT: setLayout((int)(((const luma_layout*)data)->current & 0xff)); break;
    case LUMA_SHELL_LOCK: setLocked(((const luma_value*)data)->value != 0, c); break;
    case LUMA_SHELL_CAPTURE: capture(c, *(const luma_shell_capture*)data); break;
    default: fail(c, type, ENOSYS, "unknown request"); break;
    }
}

}  // namespace ws
