// Life cycle, the poll loop, timers and settings.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>

#include <base/files.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <base/system.h>

#include <luma/session.h>

#include "compositor.h"
#include "control.h"
#include "server.h"

namespace ws {

namespace {
constexpr Nanos kFrameInterval = 16666667;      // 60 Hz
constexpr Nanos kPingTimeout = 3000 * kMs;
constexpr Nanos kIdleStep = 60000 * kMs;
}  // namespace

Server::Server(const Options& o) : options(o) {}

Server::~Server()
{
    control.reset();
    for (auto& c : clients) dropClient(c.get());
    reapClients();
    for (auto& g : ghosts) freeSurface(g->image);
    freeSurface(themeFade);
    if (listenFd >= 0) close(listenFd);
    compositor.reset();
    backend.reset();
}

bool Server::start(std::string* error)
{
    installFaultHandler();
    signal(SIGPIPE, SIG_IGN);
    if (options.headless) backend = makeHeadlessBackend(options.width, options.height);
#ifdef MINIOS_X11
    else backend = makeX11Backend();
#else
    else backend = makeDeviceBackend();
#endif
    if (!backend->start(*this, error)) return false;
    screen = backend->screen();
    workArea = screen;
    compositor = std::make_unique<Compositor>(*this);
    compositor->resize(screen.w, screen.h);
    lastInput = now();

    openPrefs("");
    loadSettings(true);
    applyMode();
    pointerX = px = screen.x + screen.w / 2;
    pointerY = py = screen.y + screen.h / 2;
    compositor->moveCursor(px, py);
    loadCursors();
    updateCursor();

    std::string path = options.socketPath.empty() ? base::rootPath(LUMA_SOCKET) : options.socketPath;
    struct sockaddr_un addr {};
    if (path.size() >= sizeof(addr.sun_path)) {
        *error = "socket path too long: " + path;
        return false;
    }
    base::makeDirs(base::pathParent(path));
    unlink(path.c_str());
    listenFd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    if (listenFd < 0 || bind(listenFd, (struct sockaddr*)&addr, sizeof(addr)) < 0 || listen(listenFd, 64) < 0) {
        *error = "cannot listen on " + path + ": " + strerror(errno);
        return false;
    }
    chmod(path.c_str(), 0666);          // every user's programs are clients
    fcntl(listenFd, F_SETFL, fcntl(listenFd, F_GETFL, 0) | O_NONBLOCK);
    fcntl(listenFd, F_SETFD, FD_CLOEXEC);
    writeTokens();

    if (!options.controlPath.empty()) {
        control = std::make_unique<Control>(*this, options.controlPath);
        if (!control->ok()) {
            *error = "cannot listen on " + options.controlPath;
            return false;
        }
    }
    info("%s display %dx%d, socket %s", backend->name(), screen.w, screen.h, path.c_str());
    scheduleFrame();
    return true;
}

void Server::writeTokens()
{
    for (auto& t : tokens) {
        size_t got = 0;
        while (got < sizeof(t)) {
            ssize_t n = getrandom(t + got, sizeof(t) - got, 0);
            if (n <= 0) break;
            got += (size_t)n;
        }
        if (got < sizeof(t)) {          // no getrandom: the device does the same job
            int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
            if (fd < 0 || read(fd, t, sizeof(t)) != (ssize_t)sizeof(t))
                base::logError("no random numbers for the tokens: privileged clients cannot connect");
            if (fd >= 0) close(fd);
        }
    }
    std::string path = options.tokensPath.empty() ? base::rootPath(LUMA_TOKENS) : options.tokensPath;
    base::makeDirs(base::pathParent(path));
    std::string text;
    for (int i = 0; i < 3; i++) text += base::format("%u %s\n", kTokenRights[i], base::hex(tokens[i], 16).c_str());
    unlink(path.c_str());
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0 || fchmod(fd, 0600) < 0 || write(fd, text.data(), text.size()) != (ssize_t)text.size())
        base::logError("cannot write %s: %s", path.c_str(), strerror(errno));
    if (fd >= 0) close(fd);
}

// --- Settings ------------------------------------------------------------------------
void Server::openPrefs(const std::string& home)
{
    prefsHome = home;
    auto make = [&](const char* domain) {
        return home.empty() ? std::make_unique<base::Prefs>(domain)
                            : std::make_unique<base::Prefs>(domain, home);
    };
    prefAppearance = make("appearance");
    prefInput = make("input");
    prefDisplay = make("display");
    prefDesktop = make("desktop");
}

bool Server::resolveDark() const
{
    if (themeMode == "dark") return true;
    if (themeMode != "auto") return false;
    time_t t = time(nullptr);
    struct tm tm {};
    localtime_r(&t, &tm);
    return tm.tm_hour < 7 || tm.tm_hour >= 19;  // dark from evening to morning
}

void Server::loadSettings(bool first)
{
    Settings old = settings;
    Settings s;
    std::string effects = prefAppearance->get("effects", "balanced");
    prefQuality = effects == "performance" ? 0 : effects == "high" ? 2 : 1;
    s.reduceTransparency = prefAppearance->getBool("reduce_transparency", false);
    s.reduceMotion = prefAppearance->getBool("reduce_motion", false);
    s.highContrast = prefAppearance->getBool("high_contrast", false);
    themeMode = prefAppearance->get("mode", "light");
    s.dark = resolveDark();
    s.repeatDelay = prefInput->getInt("repeat_delay", 400);
    s.repeatRate = clampv(prefInput->getInt("repeat_rate", 30), 1, 100);
    s.doubleClickMs = clampv(prefInput->getInt("double_click_ms", 400), 100, 2000);
    s.pointerSpeed = prefInput->getDouble("pointer_speed", 1.0);
    s.scrollSpeed = prefInput->getDouble("scroll_speed", 3.0);
    s.naturalScroll = prefInput->getBool("natural_scroll", false);
    s.leftHanded = prefInput->getBool("left_handed", false);
    s.cursorTheme = prefInput->get("cursor_theme", "Luma");
    s.switchKey = prefInput->get("switch", "alt_shift");
    s.layouts = prefInput->getList("layouts");
    if (s.layouts.empty()) s.layouts = {"us", "ua"};
    s.workspaces = clampv(prefDesktop->getInt("workspaces", 3), 1, 16);
    s.snap = prefDesktop->getBool("snap", true);
    s.minimizeAnimation = prefDesktop->getBool("minimize_animation", true);
    s.displayW = prefDisplay->getInt("width", 0);
    s.displayH = prefDisplay->getInt("height", 0);
    s.scale = clampv(prefDisplay->getDouble("scale", 1.0), 0.5, 4.0);
    s.blankMinutes = prefDisplay->getInt("blank_minutes", 10);
    s.quality = prefQuality;
    qualityLoweredAt = 0;
    slowFrames = 0;

    // A theme change cross-fades from a picture of the old screen.
    if (!first && s.dark != old.dark && old.quality > 0 && !old.reduceMotion && !locked) {
        freeSurface(themeFade);
        compositor->copyScreen(themeFade, false);
        themeFadeStart = now();
    }
    settings = s;

    std::vector<int> ids;
    for (const std::string& name : s.layouts) {
        int id = layoutByName(base::lower(base::trim(name)));
        if (id >= 0 && std::find(ids.begin(), ids.end(), id) == ids.end() && ids.size() < 8) ids.push_back(id);
    }
    if (ids.empty()) ids.push_back(0);
    if (ids != activeLayouts) {
        int current = activeLayouts.empty() ? -1 : activeLayouts[(size_t)layout % activeLayouts.size()];
        activeLayouts = ids;
        layout = 0;
        for (size_t i = 0; i < ids.size(); i++)
            if (ids[i] == current) layout = (int)i;
        if (!first) sendLayout();
    }
    if ((uint32_t)s.workspaces != workspaceCount) {
        workspaceCount = (uint32_t)s.workspaces;
        for (Window* w : stack)
            if (w->workspace >= workspaceCount) {
                w->workspace = workspaceCount - 1;
                sendConfigure(w);
                markInfo(w);
            }
        if (workspace >= workspaceCount) setWorkspace(workspaceCount - 1, false);
        if (!first) sendWorkspace();
    }
    if (first) return;
    if (s.cursorTheme != old.cursorTheme || s.scale != old.scale) {
        loadCursors();
        applyCursor();
    }
    if (s.displayW != old.displayW || s.displayH != old.displayH) applyMode();
    if (s.scale != old.scale) screenChanged();
    if (s.quality != old.quality || s.dark != old.dark || s.reduceTransparency != old.reduceTransparency ||
        s.highContrast != old.highContrast) {
        for (Window* w : stack) compositor->dropCaches(w);
        compositor->damageAll();
    }
    scheduleFrame();
}

void Server::applyMode()
{
    if (settings.displayW <= 0 || settings.displayH <= 0) return;
    if (settings.displayW == screen.w && settings.displayH == screen.h) return;
    if (!backend->setMode(settings.displayW, settings.displayH)) {
        base::logError("display mode %dx%d is not available", settings.displayW, settings.displayH);
        return;
    }
    screen = backend->screen();
    info("display mode %dx%d", screen.w, screen.h);
    compositor->resize(screen.w, screen.h);
    workArea = Rect();                  // force the recalculation below
    updateWorkArea();
}

void Server::screenChanged()
{
    pointerX = clampv(pointerX, (double)screen.x, (double)screen.right() - 1);
    pointerY = clampv(pointerY, (double)screen.y, (double)screen.bottom() - 1);
    px = (int)pointerX;
    py = (int)pointerY;
    compositor->moveCursor(px, py);
    luma_screen s{};
    s.version = LUMA_PROTOCOL_VERSION;
    s.width = screen.w;
    s.height = screen.h;
    s.scale = (float)settings.scale;
    s.work = workArea.luma();
    for (auto& c : clients) {
        if (!c->hello || c->dead) continue;
        s.client = c->id;
        s.rights = c->rights;
        sendMsg(c.get(), s, LUMA_SCREEN, 0);
    }
    // Tiled windows follow the new work area, free ones stay reachable.
    for (size_t i = 0; i < stack.size(); i++) {
        Window* w = stack[i];
        if (!isManaged(w)) {
            if ((w->kind == LUMA_KIND_POPUP || w->kind == LUMA_KIND_TOOLTIP) && !w->userPlaced) placePopup(w);
            continue;
        }
        if (w->state & LUMA_STATE_FULLSCREEN) setRect(w, screen, false);
        else if (w->state & LUMA_STATE_ZOOMED) setRect(w, snapRect(w, Snap::Zoom), false);
        else if (w->state & LUMA_STATE_SNAPPED) setRect(w, snapRect(w, w->snap), false);
        else keepReachable(w);
        sendConfigure(w);
    }
    overviewRelayout();
    compositor->damageAll();
    pointerMoved();
}

// --- Loop ------------------------------------------------------------------------------
bool Server::busy() const
{
    Nanos t = now();
    if (frameNeeded || compositor->pending() || sceneAnimating(t) || settleAt || overviewVisible(t) !=
        (overviewMode == LUMA_OVERVIEW_ALL || overviewMode == LUMA_OVERVIEW_APP))
        return true;
    for (const Window* w : stack)
        if (w->cfgPending || (w->mapped && w->ackSerial < w->sizeSerial)) return true;
    for (const auto& c : clients)
        if (c->outHead < c->out.size() || c->dead) return true;
    return false;
}

Nanos Server::nextDeadline() const
{
    Nanos t = now(), best = 0;
    auto consider = [&best](Nanos when) {
        if (when && (!best || when < best)) best = when;
    };
    if (frameNeeded || compositor->pending() || sceneAnimating(t) || overviewVisible(t))
        consider(std::max(t, lastFrame + kFrameInterval));
    if (repeatCode) consider(repeatAt);
    if (settleAt) consider(settleAt);
    if (cursorFrameAt) consider(cursorFrameAt);
    if (dnd.dropped) consider(dnd.deadline);
    if (qualityLoweredAt) consider(qualityLoweredAt + 60000 * kMs);
    if (themeMode == "auto") consider(themeCheckAt + kIdleStep);
    for (const Window* w : stack)
        if (w->cfgPending) consider(w->cfgSentAt + 250 * kMs);
    bool listeners = false, inhibited = false;
    for (const auto& c : clients) {
        if (c->pingOut && c->responding) consider(c->pingSent + kPingTimeout);
        listeners = listeners || c->subscribed;
        inhibited = inhibited || c->idleInhibit;
    }
    if (!inhibited) {
        if (listeners) consider(lastInput + (Nanos)(idleReported + 1) * kIdleStep);
        if (settings.blankMinutes > 0 && !blanked)
            consider(lastInput + (Nanos)settings.blankMinutes * kIdleStep);
    }
    return best;
}

void Server::runTimers()
{
    Nanos t = now();
    for (size_t i = 0; i < stack.size(); i++)
        if (stack[i]->cfgPending && t >= stack[i]->cfgSentAt + 250 * kMs) sendConfigure(stack[i]);

    if (repeatCode && t >= repeatAt) {
        Nanos period = 1000 * kMs / (Nanos)clampv(settings.repeatRate, 1, 100);
        Window* target = keyTarget();
        int burst = 0;
        while (repeatCode && t >= repeatAt && burst++ < 4) {
            if (target) sendKey(target, repeatCode, 2);
            repeatAt += period;
        }
        if (t >= repeatAt) repeatAt = t + period;       // we were held up: no catching up
    }
    for (auto& c : clients) {
        if (c->pingOut && c->responding && t >= c->pingSent + kPingTimeout) {
            c->responding = false;
            markApp(c.get());
            updateCursor();
            info("client %u (%s) is not responding", c->id, c->appId.c_str());
        }
    }
    bool inhibited = false;
    for (auto& c : clients) inhibited = inhibited || c->idleInhibit;
    if (!inhibited) {
        uint32_t steps = (uint32_t)((t - lastInput) / kIdleStep);
        if (steps > idleReported) {
            idleReported = steps;
            sendIdle(steps * 60);
        }
        if (settings.blankMinutes > 0 && !blanked && t - lastInput >= (Nanos)settings.blankMinutes * kIdleStep) {
            blanked = true;
            backend->blank(true);
        }
    }
    if (dnd.dropped && t >= dnd.deadline) dndEnd(0);
    if (settleAt && t >= settleAt) {
        settleAt = 0;
        scheduleFrame();
    }
    if (cursorFrameAt && t >= cursorFrameAt) {
        cursorFrame++;
        applyCursor();
    }
    if (themeMode == "auto" && t >= themeCheckAt + kIdleStep) {
        themeCheckAt = t;
        if (resolveDark() != settings.dark) loadSettings(false);
    }
    // The lower quality gets another chance after a minute.
    if (qualityLoweredAt && t >= qualityLoweredAt + 60000 * kMs) {
        qualityLoweredAt = 0;
        if (settings.quality != prefQuality) {
            settings.quality = prefQuality;
            info("effects: trying the configured quality again");
            for (Window* w : stack) compositor->dropCaches(w);
            compositor->damageAll();
        }
    }

    if ((frameNeeded || compositor->pending() || sceneAnimating(t) || overviewVisible(t)) &&
        t >= lastFrame + kFrameInterval) {
        frameNeeded = false;
        lastFrame = t;
        bool drew = compositor->frame(t);
        afterFrame(t);
        if (sceneAnimating(t)) frameNeeded = true;
        // Frames that keep missing the 60 Hz budget by far: give up effects
        // (blur first, then animations and soft shadows) instead of stuttering.
        if (drew && !options.manualClock && settings.quality > 0) {
            slowFrames = compositor->lastMs > 28.0 ? slowFrames + 1 : std::max(0, slowFrames - 1);
            if (slowFrames >= 20) {
                slowFrames = 0;
                settings.quality--;
                qualityLoweredAt = t;
                info("effects: frames take %.0f ms, lowering quality to %s", compositor->lastMs,
                              settings.quality ? "balanced" : "performance");
                for (Window* w : stack) compositor->dropCaches(w);
                compositor->damageAll();
            }
        }
    }
}

void Server::advanceClock(Nanos by)
{
    if (!options.manualClock) return;
    while (by) {
        Nanos step = std::min<Nanos>(by, 4 * kMs);
        manualNow += step;
        by -= step;
        runTimers();
    }
}

void Server::iterate(int timeoutMs)
{
    std::vector<struct pollfd> fds;
    auto add = [&fds](int fd, short events) {
        if (fd >= 0) fds.push_back({fd, events, 0});
        return fds.size() - 1;
    };
    size_t iListen = add(listenFd, POLLIN);
    bool hasListen = listenFd >= 0;
    int inFd = backend->inputFd();
    size_t iInput = add(inFd, POLLIN);
    base::Prefs* prefs[4] = {prefAppearance.get(), prefInput.get(), prefDisplay.get(), prefDesktop.get()};
    size_t iPrefs[4];
    int prefFd[4];
    for (int i = 0; i < 4; i++) {
        prefFd[i] = prefs[i] ? prefs[i]->watchFd() : -1;
        iPrefs[i] = add(prefFd[i], POLLIN);
    }
    size_t controlFirst = fds.size();
    if (control) control->collect(fds);
    size_t controlCount = fds.size() - controlFirst;
    size_t clientFirst = fds.size();
    std::vector<Client*> polled;
    for (auto& c : clients) {
        if (c->fd < 0 || c->dead) continue;
        add(c->fd, (short)(POLLIN | (c->outHead < c->out.size() ? POLLOUT : 0)));
        polled.push_back(c.get());
    }

    if (!options.manualClock) {
        Nanos t = now(), due = nextDeadline();
        if (due) {
            int wait = due <= t ? 0 : (int)std::min<Nanos>((due - t + kMs - 1) / kMs, 60000);
            if (timeoutMs < 0 || wait < timeoutMs) timeoutMs = wait;
        }
    }
    if (control && control->waiting() && (timeoutMs < 0 || timeoutMs > 5)) timeoutMs = 5;
    int n = poll(fds.data(), (nfds_t)fds.size(), timeoutMs);
    if (n > 0) {
        if (inFd >= 0 && (fds[iInput].revents & (POLLIN | POLLHUP | POLLERR))) backend->readInput(*this);
        if (hasListen && (fds[iListen].revents & POLLIN)) acceptClients();
        bool reload = false;
        for (int i = 0; i < 4; i++)
            if (prefFd[i] >= 0 && (fds[iPrefs[i]].revents & POLLIN)) reload = prefs[i]->reload() || reload;
        if (reload) loadSettings(false);
        for (size_t i = 0; i < polled.size(); i++) {
            Client* c = polled[i];
            short re = fds[clientFirst + i].revents;
            if (c->dead) continue;
            if (re & POLLOUT) flushClient(c);
            if (re & POLLIN) readClient(c);
            else if (re & (POLLHUP | POLLERR)) dropClient(c);
        }
        if (control) control->dispatch(fds, controlFirst, controlCount);
    }
    // Memory a client took away under our hands: the reads were answered with
    // zeros by the fault handler; the client is not worth keeping.
    if (anyMappingFaulted()) {
        for (auto& c : clients)
            for (auto& b : c->buffers)
                if (mappingFaulted(b.second->map) && !c->dead)
                    fail(c.get(), 0, EFAULT, "shared memory was truncated");
    }
    runTimers();
    reapClients();
    flushInfo();
    compositor->presentCursor();        // the pointer does not wait for the next frame
    if (compositor->pending() && !frameNeeded) scheduleFrame();
    if (control) control->tick();
}

int Server::run()
{
    while (!quitRequested) iterate(-1);
    return 0;
}

}  // namespace ws
