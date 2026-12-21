#include "control.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include <minios/input.h>

#include <base/files.h>
#include <base/json.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <base/system.h>

#include "compositor.h"

namespace ws {

Control::Control(Server& server, const std::string& path) : s_(server), path_(path)
{
    struct sockaddr_un addr {};
    if (path.size() >= sizeof(addr.sun_path)) return;
    unlink(path.c_str());
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    if (fd < 0 || bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0 || listen(fd, 8) < 0) {
        if (fd >= 0) close(fd);
        return;
    }
    chmod(path.c_str(), 0600);          // whoever may inject input owns the session
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    listen_ = fd;
}

Control::~Control()
{
    for (Conn& c : conns_) close(c.fd);
    if (listen_ >= 0) {
        close(listen_);
        unlink(path_.c_str());
    }
}

bool Control::waiting() const
{
    for (const Conn& c : conns_)
        if (c.waitIdle) return true;
    return false;
}

void Control::collect(std::vector<struct pollfd>& fds)
{
    polled_.clear();
    fds.push_back({listen_, POLLIN, 0});
    polled_.push_back(listen_);
    for (Conn& c : conns_) {
        // A connection that waits for an answer sends nothing new.
        fds.push_back({c.fd, (short)(c.waitIdle ? 0 : POLLIN), 0});
        polled_.push_back(c.fd);
    }
}

void Control::reply(Conn& c, const std::string& text)
{
    std::string out = text + "\n";
    size_t done = 0;
    while (done < out.size()) {
        // Blocking is fine here: answers are short and the peer is a test.
        ssize_t n = send(c.fd, out.data() + done, out.size() - done, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd p = {c.fd, POLLOUT, 0};
            if (poll(&p, 1, 2000) <= 0) break;
            continue;
        }
        if (n <= 0) break;
        done += (size_t)n;
    }
}

void Control::dispatch(const std::vector<struct pollfd>& fds, size_t first, size_t count)
{
    for (size_t i = 0; i < count && i < polled_.size(); i++) {
        const struct pollfd& p = fds[first + i];
        if (!p.revents) continue;
        if (p.fd == listen_) {
            int fd = accept(listen_, nullptr, nullptr);
            if (fd < 0) continue;
            if (conns_.size() >= 16) {
                close(fd);
                continue;
            }
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
            fcntl(fd, F_SETFD, FD_CLOEXEC);
            Conn c;
            c.fd = fd;
            conns_.push_back(c);
            continue;
        }
        size_t at = conns_.size();
        for (size_t k = 0; k < conns_.size(); k++)
            if (conns_[k].fd == p.fd) at = k;
        if (at == conns_.size()) continue;
        char buf[4096];
        ssize_t n = recv(p.fd, buf, sizeof(buf), 0);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (n <= 0 || conns_[at].in.size() + (size_t)n > 1u << 20) {
            close(p.fd);
            conns_.erase(conns_.begin() + (long)at);
            continue;
        }
        conns_[at].in.append(buf, (size_t)n);
        // One command at a time: a waiting command holds back the rest.
        for (;;) {
            Conn& c = conns_[at];
            size_t nl = c.in.find('\n');
            if (nl == std::string::npos || c.waitIdle) break;
            std::string text = c.in.substr(0, nl);
            c.in.erase(0, nl + 1);
            if (!text.empty() && text.back() == '\r') text.pop_back();
            line(c, text);
        }
    }
}

void Control::tick()
{
    for (size_t i = 0; i < conns_.size(); i++) {
        if (!conns_[i].waitIdle) continue;
        bool idle = !s_.busy();
        if (!idle && monotonicNow() < conns_[i].deadline) continue;
        conns_[i].waitIdle = false;
        reply(conns_[i], idle ? "ok" : "error timeout");
        for (;;) {                      // commands that queued up meanwhile
            Conn& c = conns_[i];
            size_t nl = c.in.find('\n');
            if (nl == std::string::npos || c.waitIdle) break;
            std::string text = c.in.substr(0, nl);
            c.in.erase(0, nl + 1);
            line(c, text);
        }
    }
}

void Control::line(Conn& c, const std::string& text)
{
    std::vector<std::string> args = base::split(base::trim(text), ' ', false);
    if (args.empty()) return reply(c, "error empty command");
    size_t sp = text.find(' ');
    std::string rest = sp == std::string::npos ? "" : text.substr(sp + 1);
    std::string answer = run(c, args, rest);
    if (!answer.empty()) reply(c, answer);
}

static const char* kindName(uint32_t k)
{
    switch (k) {
    case LUMA_KIND_NORMAL: return "normal";
    case LUMA_KIND_DIALOG: return "dialog";
    case LUMA_KIND_UTILITY: return "utility";
    case LUMA_KIND_POPUP: return "popup";
    case LUMA_KIND_TOOLTIP: return "tooltip";
    case LUMA_KIND_DESKTOP: return "desktop";
    case LUMA_KIND_DOCK: return "dock";
    case LUMA_KIND_PANEL: return "panel";
    case LUMA_KIND_OVERLAY: return "overlay";
    case LUMA_KIND_NOTIFICATION: return "notification";
    case LUMA_KIND_LOCK: return "lock";
    }
    return "unknown";
}

std::string Control::windowsJson() const
{
    base::Json list = base::Json::array();
    int order = 0;
    std::vector<Window*> shown = s_.ordered();
    // Top first: what is on screen in its real stacking, then the hidden rest.
    std::vector<Window*> all(shown.rbegin(), shown.rend());
    for (size_t i = s_.stack.size(); i-- > 0;)
        if (std::find(all.begin(), all.end(), s_.stack[i]) == all.end()) all.push_back(s_.stack[i]);
    for (Window* w : all) {
        base::Json state = base::Json::array();
        uint32_t st = s_.stateBits(w);
        static const struct { uint32_t bit; const char* name; } names[] = {
            {LUMA_STATE_FOCUSED, "focused"}, {LUMA_STATE_MINIMIZED, "minimized"},
            {LUMA_STATE_ZOOMED, "zoomed"}, {LUMA_STATE_FULLSCREEN, "fullscreen"},
            {LUMA_STATE_SNAPPED, "snapped"}, {LUMA_STATE_RESIZING, "resizing"},
            {LUMA_STATE_VISIBLE, "visible"}, {LUMA_STATE_BLOCKED, "blocked"}};
        for (auto& n : names)
            if (st & n.bit) state.push(n.name);
        if (!w->mapped) state.push("unmapped");
        if (s_.isShown(w)) state.push("shown");
        base::Json rect = base::Json::array({w->rect.x, w->rect.y, w->rect.w, w->rect.h});
        list.push(base::Json::object({
            {"id", (int64_t)w->gid},
            {"local", (int64_t)w->id},
            {"client", (int64_t)w->client->id},
            {"pid", w->client->pid},
            {"app", w->client->appId},
            {"title", w->title},
            {"kind", kindName(w->kind)},
            {"state", state},
            {"rect", rect},
            {"order", order++},
            {"workspace", (int64_t)w->workspace},
        }));
    }
    return list.dump();
}

static bool number(const std::string& text, double* out)
{
    return base::parseDouble(text, out);
}

std::string Control::run(Conn& c, const std::vector<std::string>& a, const std::string& rest)
{
    const std::string& cmd = a[0];
    double x = 0, y = 0;
    auto buttonOf = [](const std::string& s) -> uint32_t {
        if (s == "left") return 1;
        if (s == "right") return 2;
        if (s == "middle") return 3;
        int64_t v = 0;
        return base::parseInt(s, &v) && v >= 1 && v <= 5 ? (uint32_t)v : 0;
    };
    if (cmd == "move" || cmd == "rel") {
        if (a.size() != 3 || !number(a[1], &x) || !number(a[2], &y)) return "error usage: " + cmd + " X Y";
        if (cmd == "move") s_.inputPosition(x, y);
        else s_.inputMotion(x, y);
        return "ok";
    }
    if (cmd == "down" || cmd == "up") {
        uint32_t b = a.size() == 2 ? buttonOf(a[1]) : a.size() == 1 ? 1 : 0;
        if (!b) return "error usage: " + cmd + " [1-5|left|right|middle]";
        s_.inputButton(b, cmd == "down");
        return "ok";
    }
    if (cmd == "click") {
        uint32_t b = a.size() >= 2 ? buttonOf(a[1]) : 1;
        int64_t count = 1;
        if (!b || (a.size() >= 3 && (!base::parseInt(a[2], &count) || count < 1 || count > 3)) || a.size() > 3)
            return "error usage: click [BUTTON [COUNT]]";
        for (int64_t i = 0; i < count; i++) {
            s_.inputButton(b, true);
            s_.inputButton(b, false);
        }
        return "ok";
    }
    if (cmd == "scroll") {
        if (a.size() < 2 || a.size() > 3 || !number(a[1], &y) || (a.size() == 3 && !number(a[2], &x)))
            return "error usage: scroll VERTICAL [HORIZONTAL]";
        s_.inputScroll(y, x);
        return "ok";
    }
    if (cmd == "key") {
        int code = a.size() >= 2 ? keyCodeByName(base::lower(a[1])) : -1;
        if (code < 0 || a.size() > 3) return "error usage: key NAME [down|up]";
        if (a.size() == 3 && a[2] != "down" && a[2] != "up") return "error usage: key NAME [down|up]";
        if (a.size() == 2 || a[2] == "down") s_.inputKey((uint32_t)code, true);
        if (a.size() == 2 || a[2] == "up") s_.inputKey((uint32_t)code, false);
        return "ok";
    }
    if (cmd == "type") {
        // The text as key presses in the active layout.  \n and \t are keys.
        std::string text = base::replaceAll(base::replaceAll(rest, "\\n", "\n"), "\\t", "\t");
        if (!base::utf8Valid(text)) return "error text is not UTF-8";
        int id = s_.activeLayouts.empty() ? 0 : s_.activeLayouts[(size_t)s_.layout % s_.activeLayouts.size()];
        std::vector<uint32_t> cps;
        for (size_t i = 0; i < text.size();) {
            unsigned ch = (unsigned char)text[i];
            int n = ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
            uint32_t cp = n == 1 ? ch : ch & (0xff >> (n + 1));
            for (int k = 1; k < n; k++) cp = cp << 6 | ((unsigned char)text[i + (size_t)k] & 0x3f);
            cps.push_back(cp);
            i += (size_t)n;
        }
        for (uint32_t cp : cps) {
            uint32_t code = 0;
            bool shift = false, altgr = false;
            if (cp == '\n') code = KEY_ENTER;
            else if (cp == '\t') code = KEY_TAB;
            else if (!keyForChar(id, cp, &code, &shift, &altgr))
                return base::format("error U+%04X cannot be typed in layout %s", cp, layoutId(id));
            // Caps Lock would turn the letters around.
            if (s_.capsLock) s_.inputKey(KEY_CAPSLOCK, true), s_.inputKey(KEY_CAPSLOCK, false);
            if (shift) s_.inputKey(KEY_LEFTSHIFT, true);
            if (altgr) s_.inputKey(KEY_RIGHTALT, true);
            s_.inputKey(code, true);
            s_.inputKey(code, false);
            if (altgr) s_.inputKey(KEY_RIGHTALT, false);
            if (shift) s_.inputKey(KEY_LEFTSHIFT, false);
        }
        return "ok";
    }
    if (cmd == "screenshot") {
        if (a.size() < 2 || a.size() > 3) return "error usage: screenshot FILE.png [nocursor]";
        s_.compositor->frame(s_.now());
        Surface shot{};
        s_.compositor->copyScreen(shot, !(a.size() == 3 && a[2] == "nocursor"));
        if (!shot.pixels) return "error out of memory";
        void* png = nullptr;
        size_t size = 0;
        bool encoded = gfx_image_encode_png(&shot, &png, &size);
        int w = shot.width, h = shot.height;
        freeSurface(shot);
        if (!encoded) return "error cannot encode the picture";
        bool written = base::writeFile(a[1], std::string_view((const char*)png, size));
        free(png);
        return written ? base::format("ok %d %d", w, h) : "error cannot write " + a[1];
    }
    if (cmd == "windows") return "ok " + windowsJson();
    if (cmd == "wait-idle") {
        int64_t ms = 2000;
        if (a.size() > 2 || (a.size() == 2 && (!base::parseInt(a[1], &ms) || ms < 0 || ms > 600000)))
            return "error usage: wait-idle [MS]";
        if (s_.options.manualClock) {
            // Virtual time: run it forward until everything has settled.
            for (int64_t spent = 0; s_.busy() && spent < ms; spent += 4) {
                s_.advanceClock(4 * kMs);
                s_.iterate(0);
            }
            return s_.busy() ? "error timeout" : "ok";
        }
        if (!s_.busy()) return "ok";
        c.waitIdle = true;
        c.deadline = monotonicNow() + (Nanos)ms * kMs;
        return "";
    }
    if (cmd == "advance") {
        int64_t ms = 0;
        if (a.size() != 2 || !base::parseInt(a[1], &ms) || ms < 0 || ms > 3600000) return "error usage: advance MS";
        if (!s_.options.manualClock) return "error the clock is not manual (time manual)";
        s_.advanceClock((Nanos)ms * kMs);
        return "ok";
    }
    if (cmd == "time") {
        if (a.size() != 2 || (a[1] != "manual" && a[1] != "real")) return "error usage: time manual|real";
        bool manual = a[1] == "manual";
        if (manual != s_.options.manualClock) {
            // Keep "now" continuous across the switch.
            Nanos t = s_.now();
            s_.options.manualClock = manual;
            if (manual) s_.manualNow = t;
            else return "error the manual clock cannot be left (timestamps would jump)";
        }
        return "ok";
    }
    if (cmd == "screen")
        return base::format("ok %d %d %d %d %d %d", s_.screen.w, s_.screen.h, s_.workArea.x, s_.workArea.y,
                            s_.workArea.w, s_.workArea.h);
    if (cmd == "pointer") return base::format("ok %d %d %u", s_.px, s_.py, s_.shownCursor);
    if (cmd == "state") {
        base::Json j = base::Json::object({
            {"focus", (int64_t)(s_.focus ? s_.focus->gid : 0)},
            {"workspace", (int64_t)s_.workspace},
            {"workspaces", (int64_t)s_.workspaceCount},
            {"layout", layoutId(s_.activeLayouts.empty() ? 0 : s_.activeLayouts[(size_t)s_.layout % s_.activeLayouts.size()])},
            {"locked", s_.locked},
            {"overview", (int64_t)s_.overviewMode},
            {"quality", s_.settings.quality},
            {"dark", s_.settings.dark},
            {"clients", (int64_t)s_.clients.size()},
            {"cursor", (int64_t)s_.shownCursor},
            {"caps", s_.capsLock},
        });
        return "ok " + j.dump();
    }
    if (cmd == "stats") {
        if (a.size() == 2 && a[1] == "reset") {
            s_.compositor->history.clear();
            return "ok";
        }
        std::vector<float> h = s_.compositor->history;
        std::sort(h.begin(), h.end());
        double sum = 0;
        for (float v : h) sum += v;
        base::Json j = base::Json::object({
            {"frames", (int64_t)h.size()},
            {"mean_ms", h.empty() ? 0.0 : sum / (double)h.size()},
            {"median_ms", h.empty() ? 0.0 : (double)h[h.size() / 2]},
            {"p95_ms", h.empty() ? 0.0 : (double)h[std::min(h.size() - 1, h.size() * 95 / 100)]},
            {"max_ms", h.empty() ? 0.0 : (double)h.back()},
            {"last_area", (int64_t)s_.compositor->lastArea},
        });
        return "ok " + j.dump();
    }
    if (cmd == "verify") return s_.compositor->verify() ? "ok" : "error incremental composition differs";
    if (cmd == "mode") {
        int64_t w = 0, h = 0;
        if (a.size() != 3 || !base::parseInt(a[1], &w) || !base::parseInt(a[2], &h)) return "error usage: mode W H";
        if (w < 320 || h < 200 || w > 8192 || h > 8192) return "error size out of range";
        s_.settings.displayW = (int)w;
        s_.settings.displayH = (int)h;
        s_.applyMode();
        return s_.screen.w == w && s_.screen.h == h ? "ok" : "error mode not available";
    }
    if (cmd == "pref") {
        // pref DOMAIN KEY VALUE: written like Settings would, then followed live.
        if (a.size() < 4) return "error usage: pref DOMAIN KEY VALUE";
        base::Prefs* p = a[1] == "appearance" ? s_.prefAppearance.get() : a[1] == "input" ? s_.prefInput.get()
                         : a[1] == "display" ? s_.prefDisplay.get() : a[1] == "desktop" ? s_.prefDesktop.get() : nullptr;
        if (!p) return "error unknown domain";
        size_t at = rest.find(a[2], a[1].size());
        std::string value = base::trim(rest.substr(at + a[2].size()));
        if (!p->set(a[2].c_str(), value)) return "error cannot write the preference";
        s_.loadSettings(false);
        return "ok";
    }
    if (cmd == "quit") {
        s_.quitRequested = true;
        return "ok";
    }
    return "error unknown command " + cmd;
}

}  // namespace ws
