#include "page.h"
#include "hosted.h"
#include <cmath>
#include <cerrno>
#include <cstdlib>
#include <unistd.h>

namespace ripple
{
using namespace mk;
namespace
{
constexpr float tabHeight = 36, foot = 25;
constexpr const char* youtubeHome = "https://www.youtube.com/";
constexpr const char* telegramHome = "https://web.telegram.org/k/";
constexpr const char* steamHome = "https://store.steampowered.com/";
constexpr const char* hostedNeedsJS = "Увімкніть JavaScript у меню Ripple й оновіть сторінку.";
struct Tab {
    std::shared_ptr<Page> page, pending;
    std::shared_ptr<HostedView> hosted;
    std::shared_ptr<WebStorage> session = std::make_shared<WebStorage>();
    struct Visit {
        string url;
        float offset = -1;
    };
    vector<Visit> history;
    string destination;
    float zoom = 1;
    bool manualZoom = false;
    bool restore = false;
    int pos = -1;
    float top = 0;
    string title() const
    {
        if (pending) return "Завантаження…";
        if (!page) return "Нова вкладка";
        return page->title.empty() ? "Ripple" : page->title;
    }
    string url() const { return pending ? destination : pos >= 0 ? history[pos].url : string(); }
    void stop()
    {
        if (pending) pending->cancel.store(true);
        pending.reset();
    }
};

struct Location final : View {
    TextField* input;
    bool https = false;
    Location()
    {
        input = add<TextField>("", "Введіть вебадресу");
        input->plain = true;
        input->inlineFocus = false;
        input->font = {14};
        input->clearButton = true;
        layout.grow = 1;
    }
    Size measure(Size) override { return {310, 33}; }
    void arrange() override { input->setFrame(bounds().inset({32, 2, 9, 2})); }
    void paint(Painter& p) override
    {
        p.fill(bounds(), 16, theme().dark ? 0x88212b3b : 0xd9ffffff);
        p.stroke(bounds(), 16, input->focused() ? 2 : 1, input->focused() ? theme().accent : theme().separator);
        p.icon(https ? "symbols/lock" : "symbols/globe", {11, bounds().h / 2 - 8, 16, 16}, theme().textSecondary);
    }
    bool mouseDown(const MouseEvent&) override
    {
        input->focus();
        return true;
    }
};

class Browser final : public View
{
    Window* host;
    Location* address;
    Button *backBtn, *nextBtn, *reloadBtn, *readerBtn, *bookmarkBtn;
    vector<std::shared_ptr<Tab>> tabs;
    int active = 0, match = 0;
    int displayedFailures = 0;
    bool displayedPause = false;
    bool dragging = false;
    std::weak_ptr<Page> pressedPage;
    Hit pressed;
    float grab = 0;
    string hover;
    vector<string> favorites;
    string homepage = home;
    string defaultHome = home;
    void setHome(const string& next)
    {
        if (next.empty()) return;
        if (base::Prefs("browser").set("homepage", next)) {
            homepage = next;
            invalidate();
        } else
            showError(host, "Домівка", "Не вдалося зберегти домашню сторінку.");
    }
    struct Transfer {
        string url, file, error, savedPath;
        std::atomic<bool> cancelled{false};
        std::atomic<unsigned> bytes{0};
    };
    std::shared_ptr<Transfer> transfer;
    int timer = 0, notifications = 0, notifyFd = -1;
    std::shared_ptr<WebStorage> local = std::make_shared<WebStorage>(true);
    uint64_t nextSave = 0;
    int scriptTimer = 0;
    uint64_t scriptDue = 0;
    bool servicing = false;
    bool javascript = true;
    uint64_t lastAlert = 0;
    void scriptConsole()
    {
        if (!page() || tab().pending || hostedView()) return;
        auto& doc = *page();
        string body = "Виконано скриптів  " + std::to_string(doc.executed) +
                      "     Помилок  " + std::to_string(doc.failures);
        if (!doc.allowJS) body += "\nJavaScript вимкнено для цієї сторінки.";
        if (doc.paused) body += "\nВиконання зупинено.";
        string full = body + "\n";
        for (size_t i = 0; i < doc.console.size(); i++) {
            const auto& line = doc.console[i];
            full += "\n" + line;
            if (i + 6 >= doc.console.size()) body += "\n" + line;
        }
        showAlert(host, {.title = "Консоль JavaScript", .message = body, .buttons = {"Закрити", "Скопіювати все"}},
                  [full](int i, bool) {
                      if (i == 1) clipboard::setText(full);
                  });
    }
    void clearSiteData()
    {
        if (!page() || tab().pending || page()->storageKey.empty()) return;
        auto doc = tab().page;
        showAlert(host, {.title = "Видалити дані сайту?",
                         .message = doc->storageKey + "\nБуде очищено localStorage та дані цієї вкладки.",
                         .buttons = {"Скасувати", "Видалити"}},
                  [this, doc](int i, bool) {
                      if (i != 1 || tabs.empty() || doc != tab().page || tab().pending) return;
                      doc->local->access(doc->storageKey, "clear", {}, {});
                      doc->session->access(doc->storageKey, "clear", {}, {});
                      if (!doc->local->flush()) showError(host, "Ripple", "Не вдалося оновити сховище.");
                  });
    }
    void toggleJS()
    {
        javascript = !javascript;
        base::Prefs("browser").set("javascript", javascript);
        for (auto& t : tabs) {
            if (t->pending) t->stop();
            if (!javascript && t->hosted) {
                t->hosted.reset();
                t->page->allowJS = false;
                t->page->error = hostedNeedsJS;
                t->page->secure = false;
            }
            if (!javascript && t->page && t->page->script) {
                t->page->allowJS = false;
                t->page->paused = true;
                t->page->requests.clear();
            }
        }
        if (page()) reload();
        else update();
    }
    // One deadline for the visible page and pending storage writes.
    // Inactive pages, an idle tab and an in-flight frame need no polling.
    void scheduleService()
    {
        if (servicing) return;
        uint64_t now = base::nowMs(), due = 0;
        auto consider = [&](uint64_t at) {
            if (at && (!due || at < due)) due = at;
        };
        if (local->pending()) consider(std::max(now + 1, nextSave));
        if (!tabs.empty() && !tab().pending && page() && page()->script) {
            const auto& doc = *page();
            auto graphics = doc.graphicsWork();
            auto v = viewport();
            bool layout = doc.dirty && doc.error.empty() && v.w >= 32 * tab().zoom && v.h >= 16 * tab().zoom;
            if (layout || doc.repaint || doc.titleChanged || graphics == Page::GraphicsWork::Ready)
                consider(now + 1);
            if (!doc.paused) {
                consider(doc.wake);
                if (graphics != Page::GraphicsWork::Waiting) consider(doc.frameWake);
                if (!doc.navigation.empty() || doc.scrollRequest >= 0 || !doc.alert.empty() ||
                    (!doc.requests.empty() && doc.inFlight < 2))
                    consider(now + 1);
            }
        }
        // Compare actual timer deadlines, including the yield for overdue
        // callbacks. Frequent pointer events must not postpone a due timer.
        int delay = due <= now ? 4 : int(std::min<uint64_t>(due - now, 2147483647));
        if (scriptTimer && due && scriptDue <= now + delay) return;
        if (scriptTimer) stopTimer(scriptTimer);
        scriptTimer = 0;
        if (!due) return;
        scriptDue = now + delay;
        scriptTimer = startTimer(delay, false, [this] {
            scriptTimer = 0;
            service();
        });
    }
    void service()
    {
        if (servicing) return;
        servicing = true;
        serviceActive();
        servicing = false;
        scheduleService();
    }
    void serviceActive()
    {
        if (local->pending() && base::nowMs() >= nextSave) {
            nextSave = base::nowMs() + 1000;
            if (!local->flush() && !tabs.empty() && page()) page()->message("Не вдалося зберегти localStorage", true);
        }
        if (tabs.empty() || tab().pending || !page()) return;
        auto doc = tab().page;
        if (!doc->script) return;
        bool drawing = doc->serviceGraphics();
        uint64_t now = base::nowMs();
        bool tick = (doc->wake && now >= doc->wake) || (!drawing && doc->frameWake && now >= doc->frameWake);
        if (tick && !doc->paused) {
            doc->wake = doc->frameWake = 0;
            doc->dispatch("tick", nullptr, {}, int(drawing));
            doc->serviceGraphics();
        }
        if (doc->dirty || doc->repaint || doc->titleChanged) {
            bool titleChanged = doc->titleChanged;
            if (titleChanged) host->setTitle(tab().title() + " — Ripple");
            doc->repaint = doc->titleChanged = false;
            if (doc->dirty) ensureLayout();
            invalidate(viewport());
            if (titleChanged) invalidate(tabsRect());
            if (doc->paused != displayedPause || doc->failures != displayedFailures) invalidate(statusRect());
        }
        if (doc->paused) return;
        if (!doc->navigation.empty()) {
            string next = std::move(doc->navigation);
            doc->navigation.clear();
            visit(next);
            return;
        }
        if (doc->scrollRequest >= 0) {
            float pos = doc->scrollRequest;
            doc->scrollRequest = -1;
            scrollTo(pos);
        }
        if (!doc->alert.empty()) {
            uint64_t now = base::nowMs();
            if (!lastAlert || now - lastAlert > 1800) {
                lastAlert = now;
                showAlert(host, {.title = "Повідомлення сторінки", .message = doc->alert, .buttons = {"Гаразд"}});
            }
            doc->alert.clear();
        }
        while (!doc->requests.empty() && doc->inFlight < 2) {
            auto request = doc->requests.front();
            doc->requests.erase(doc->requests.begin());
            doc->inFlight++;
            struct Reply {
                int status = 0;
                string body;
            };
            auto reply = std::make_shared<Reply>();
            std::weak_ptr<int> guard = alive;
            runAsync([doc, request, reply] { reply->status = doc->requestData(request.url, reply->body); },
                     [this, doc, guard, request, reply] {
                         if (guard.expired() || doc->cancel.load()) return;
                         doc->inFlight--;
                         doc->dispatch("reply", nullptr, reply->body, request.id, reply->status);
                         if (!tabs.empty() && page() == doc.get()) service();
                     });
        }
    }
    bool pointer(const char* kind, const MouseEvent& e, Element* target, bool pressed = false)
    {
        if (!page() || tab().pending || !page()->script || !viewport().contains(e.pos)) return false;
        int mods = int(pressed) | (int(e.mods.ctrl) << 1) | (int(e.mods.shift) << 2) | (int(e.mods.alt) << 3);
        auto scale = tab().zoom;
        return page()->dispatch(kind, target, std::to_string(mods), int(e.pos.x / scale),
                                int((e.pos.y - tabHeight) / scale));
    }
    bool keyboard(const char* type, const KeyEvent& e)
    {
        if (!page() || tab().pending || (!page()->script && !hostedView()) || address->input->focused() ||
            e.mods.alt || e.mods.ctrl || e.mods.super)
            return false;
        string key = e.text;
        switch (e.code) {
        case KEY_LEFT: key = "ArrowLeft"; break;
        case KEY_RIGHT: key = "ArrowRight"; break;
        case KEY_UP: key = "ArrowUp"; break;
        case KEY_DOWN: key = "ArrowDown"; break;
        case KEY_ENTER: key = "Enter"; break;
        case KEY_SPACE: key = " "; break;
        case KEY_HOME: key = "Home"; break;
        case KEY_END: key = "End"; break;
        case KEY_BACKSPACE: key = "Backspace"; break;
        case KEY_DELETE: key = "Delete"; break;
        case KEY_TAB: key = "Tab"; break;
        case KEY_ESC: key = "Escape"; break;
        case KEY_PAGEUP: key = "PageUp"; break;
        case KEY_PAGEDOWN: key = "PageDown"; break;
        }
        if (key.empty() && e.base >= 32 && e.base <= 126) key += char(e.base);
        if (key.empty()) return false;
        if (auto* view = hostedView()) {
            view->key(key, string(type) == "keydown", e.mods.shift);
            return true;
        }
        bool consumed = page()->dispatch(type, page()->focused, key, e.mods.shift, e.repeat);
        service();
        return consumed;
    }
    void openDownloads()
    {
        auto result = base::launchApp("files", {base::userDir("Downloads")});
        if (!result.ok) showError(host, "Завантаження", result.error);
    }
    void done(const string& path)
    {
        base::Notification n;
        n.id = "download";
        n.title = "Збережено в «Завантаження»";
        n.body = base::pathName(path);
        n.actions.emplace_back("open", "Показати у Файлах");
        if (!base::postNotification("browser", n)) {
            showAlert(host, {.title = n.title, .message = n.body, .buttons = {"Гаразд", "Відкрити папку"}},
                      [this](int i, bool) {
                          if (i == 1) openDownloads();
                      });
            return;
        }
        int fd = base::notificationFd();
        if (fd == notifyFd) return;
        if (notifications) unwatchFd(notifications);
        notifyFd = fd;
        notifications = watchFd(fd, true, false, [this] {
            string key, action;
            while (base::nextNotificationAction(&key, &action))
                if (key == "download" && action == "open") openDownloads();
            if (base::notificationFd() < 0) {
                unwatchFd(notifications);
                notifications = 0;
                notifyFd = -1;
            }
        });
    }
    void download(string url, bool current = false)
    {
        if (transfer) {
            showError(host, "Завантаження", "Дочекайтеся завершення попереднього завантаження.");
            return;
        }
        http::Url parsed;
        if (!http::Url::parse(url, &parsed) || (parsed.scheme != "http" && parsed.scheme != "https")) return;
        if (current && (tab().pending || !page() || page()->source.empty())) return;
        string folder = base::userDir("Downloads");
        if (!base::makeDirs(folder)) {
            showError(host, "Завантаження", "Не вдалося відкрити папку.");
            return;
        }
        string name = base::pathName(parsed.path);
        if (name.empty() || name.front() == '.' || base::endsWith(parsed.path, "/")) name = parsed.host;
        for (auto& c : name)
            if (static_cast<unsigned char>(c) < 32 || c == '/' || c == '\\' || c == ':') c = '_';
        if (name.empty() || name.size() > 160 || name[0] == '.' || !base::utf8Valid(name)) name = "index";
        if (current && !base::endsWith(base::lower(name), ".html") && !base::endsWith(base::lower(name), ".htm"))
            name += ".html";
        auto job = transfer = std::make_shared<Transfer>();
        job->url = web::urlWithoutFragment(url);
        job->file = base::pathJoin(folder, base::uniqueName(folder, name));
        auto saved = current ? tab().page : std::shared_ptr<Page>{};
        std::weak_ptr<int> guard = alive;
        timer = startTimer(250, true, [this] { invalidate(statusRect()); });
        Application::get().setBadge("↓");
        runAsync(
            [job, saved, folder, name] {
                // Publish only complete files. A second download, or a document
                // created by another application, must never be overwritten.
                string tmp = base::pathJoin(folder, ".ripple-XXXXXX");
                int fd = mkstemp(tmp.data());
                if (fd < 0) {
                    job->error = base::errorText(errno);
                    return;
                }
                close(fd);
                http::Request req;
                req.url = job->url;
                req.headers = {{"User-Agent", "Mozilla/5.0 (MiniOS; x86) Ripple/1.0"}};
                req.maxBody = 32u << 20;
                req.totalMs = 90000;
                req.onProgress = [job](uint64_t done, uint64_t total) {
                    job->bytes = unsigned(done);
                    return !job->cancelled.load() && done <= 32u << 20 && total <= 32u << 20;
                };
                http::Response reply;
                bool success =
                    saved ? base::writeFile(tmp, saved->source, 0600) : http::download(req, tmp, &reply);
                if (!success)
                    job->error = saved                 ? base::errorText(errno)
                                 : reply.error.empty() ? "Помилка завантаження."
                                                       : reply.error;
                else if (!job->cancelled.load()) {
                    string target = name;
                    string mime = reply.contentType();
                    auto lower = base::lower(name);
                    if (mime == "text/html" && !base::endsWith(lower, ".html") && !base::endsWith(lower, ".htm"))
                        target += ".html";
                    if (mime == "image/png" && !base::endsWith(lower, ".png")) target += ".png";
                    if (mime == "image/jpeg" && !base::endsWith(lower, ".jpeg") && !base::endsWith(lower, ".jpg"))
                        target += ".jpg";
                    if (mime == "text/plain" && !base::endsWith(lower, ".txt")) target += ".txt";
                    job->savedPath = base::pathJoin(folder, base::uniqueName(folder, target));
                    if (link(tmp.c_str(), job->savedPath.c_str()) < 0) job->error = base::errorText(errno);
                }
                unlink(tmp.c_str());
            },
            [this, job, guard] {
                if (guard.expired()) return;
                stopTimer(timer);
                timer = 0;
                transfer.reset();
                Application::get().setBadge("");
                if (!job->cancelled.load()) {
                    if (job->error.empty())
                        done(job->savedPath);
                    else
                        showError(host, "Завантаження", job->error);
                }
                invalidate();
            });
    }
    // Callbacks observe this sentinel on the UI thread only.
    std::shared_ptr<int> alive = std::make_shared<int>(1);
    Tab& tab() { return *tabs[active]; }
    Page* page() { return tab().page.get(); }
    HostedView* hostedView() { return tab().pending ? nullptr : tab().hosted.get(); }
    Rect tabsRect() const { return {0, 0, bounds().w, tabHeight}; }
    Rect statusRect() const { return {0, bounds().h - foot, bounds().w, foot}; }
    Rect soundButton() const { return {bounds().w - 164, statusRect().y + 2, 151, foot - 4}; }
    Rect viewport() const { return {0, tabHeight, bounds().w, bounds().h - tabHeight - foot}; }
    float height() { return viewport().h / tab().zoom; }
    float limit() { return page() && !tab().pending ? std::max(0.f, page()->extent - height()) : 0; }
    void scrollTo(float y)
    {
        tab().top = std::clamp(y, 0.f, limit());
        if (page() && !tab().pending && page()->viewTop != tab().top) {
            page()->viewTop = tab().top;
            page()->dispatch("scroll");
        }
        if (!hover.empty()) invalidate(statusRect());
        hover.clear();
        if (page()) page()->hover.clear();
        invalidate(viewport());
    }
    Rect thumb()
    {
        Rect r = viewport().inset(3);
        float height = std::max(28.f, r.h * this->height() / std::max(1.f, page()->extent));
        return {r.right() - 7, r.y + (r.h - height) * tab().top / std::max(1.f, limit()), 7, height};
    }
    Rect header(int i) const
    {
        float w = std::min(230.f, (bounds().w - 54) / std::max(1, int(tabs.size())));
        return {7 + i * w, 4, w - 3, tabHeight - 8};
    }
    bool bookmarked() { return std::find(favorites.begin(), favorites.end(), tab().url()) != favorites.end(); }
    void update(bool keepAddress = false)
    {
        auto& t = tab();
        for (auto& item : tabs) {
            if (item->hosted) item->hosted->sync(viewport(), item->zoom, item.get() == &t && !t.pending);
            if (item->page && item->page->hidden != (item.get() != &t)) {
                item->page->hidden = item.get() != &t;
                if (item->page->hidden) item->page->gradients.clear();
                item->page->dispatch("visibility", nullptr, {}, item->page->hidden);
            }
        }
        backBtn->setEnabled(t.pos > 0 || bool(t.pending));
        nextBtn->setEnabled(!t.pending && t.pos + 1 < int(t.history.size()));
        reloadBtn->setEnabled(t.pending || t.page);
        bookmarkBtn->setEnabled(t.page && !t.pending && t.page->error.empty());
        reloadBtn->setIcon(t.pending ? "symbols/close" : "symbols/refresh");
        reloadBtn->tooltip = t.pending ? "Зупинити" : "Оновити";
        readerBtn->setEnabled(t.page && t.page->error.empty() && !t.pending && !t.hosted);
        readerBtn->toggled = t.page && t.page->reader;
        readerBtn->invalidate();
        bookmarkBtn->setIcon(bookmarked() ? "symbols/star-filled" : "symbols/star");
        address->https = t.page && t.page->secure && !t.pending;
        if (!keepAddress || !address->input->focused()) address->input->setText(t.url());
        address->invalidate();
        host->setTitle(t.title() + " — Ripple");
        hover.clear();
        invalidate();
        scheduleService();
    }
    void loadImages(const std::shared_ptr<Page>& doc)
    {
        for (const auto& source : doc->needed) {
            if (doc->backgrounds.size() >= 6 || doc->backgrounds.count(source)) continue;
            doc->backgrounds[source] = {};
            auto image = std::make_shared<Image>();
            std::weak_ptr<int> guard = alive;
            runAsync([doc, source, image] { doc->loadBackground(source, *image); },
                     [this, doc, guard, source, image] {
                         if (guard.expired() || !*image) return;
                         doc->backgrounds[source] = *image;
                         if (page() == doc.get()) invalidate(viewport());
                     });
        }
        doc->needed.clear();
    }
    void ensureLayout()
    {
        if (!page()) return;
        auto v = viewport();
        if (tab().hosted) {
            tab().hosted->sync(v, tab().zoom, !tab().pending);
            return;
        }
        float w = v.w / tab().zoom, h = v.h / tab().zoom;
        bool changed = page()->width != w || page()->height != h;
        bool relayout = page()->dirty;
        page()->layout(w, h);
        // Fire load handlers after a first layout, so they can read element
        // geometry. Layout and font caches are confined to the UI thread.
        if (page()->readyPending && page()->tree) {
            page()->readyPending = false;
            page()->dispatch("ready");
            // Loader scripts can measure before a UI layout exists. Give
            // their resize handlers the first real viewport and box sizes.
            if (page()->measurePending || changed) {
                page()->measurePending = false;
                page()->dispatch("resize");
            }
            if (page()->dirty) page()->layout(w, h);
        } else if (changed && !tab().pending) page()->dispatch("resize");
        if (tab().restore && tab().pos >= 0) {
            tab().restore = false;
            const auto& entry = tab().history[tab().pos];
            tab().top = entry.offset < 0 ? page()->anchor(web::urlFragment(entry.url)) : entry.offset;
        }
        if (relayout && !tab().pending && !page()->readyPending) page()->dispatch("layout");
        if (!page()->needed.empty()) loadImages(tab().page);
        if (!tab().pending) {
            tab().top = std::clamp(tab().top, 0.f, limit());
            if (page()->viewTop != tab().top) {
                page()->viewTop = tab().top;
                page()->dispatch("scroll");
            }
        }
    }
    // Commit the address and history only after a successful navigation
    // or a visible error page. Stopping a request leaves the old page intact.
    void commit(Tab& t, const string& url, int target)
    {
        if (t.pos >= 0) t.history[t.pos].offset = t.top;
        if (target >= 0) {
            t.pos = target;
            t.history[t.pos].url = url;
        } else if (t.pos < 0 || t.history[t.pos].url != url) {
            t.history.resize(t.pos + 1);
            t.history.push_back({url});
            if (t.history.size() > 160) t.history.erase(t.history.begin());
            t.pos = int(t.history.size()) - 1;
        } else
            t.history[t.pos].offset = -1;
        t.restore = true;
        t.top = 0;
    }
    void openHosted(const std::shared_ptr<Tab>& t, const string& site, int target)
    {
        if (t->page) t->page->cancel.store(true);
        t->hosted.reset();
        auto doc = t->page = std::make_shared<Page>();
        doc->url = doc->baseUrl = site;
        doc->title = hostedName(site);
        doc->allowJS = javascript;
        commit(*t, site, target);
        t->restore = false;
        if (!javascript) {
            doc->error = hostedNeedsJS;
            update();
            return;
        }
        auto view = t->hosted = std::make_shared<HostedView>(site);
        doc->error = view->error;
        std::weak_ptr<Tab> weak = t;
        std::weak_ptr<int> guard = alive;
        view->onChange = [this, weak, guard](HostedView& v, bool metadata) {
            if (guard.expired()) return;
            auto current = weak.lock();
            if (!current || current->hosted.get() != &v) return;
            auto& d = *current->page;
            bool selected = !tabs.empty() && tabs[active] == current && !current->pending;
            bool secure = bool(v.image) && v.error.empty();
            bool navigation = d.url != v.url || d.secure != secure || d.error != v.error;
            if (d.url != v.url) {
                // Replace the initial redirect, keep subsequent in-page
                // transitions (search, watch, channel) in Ripple history.
                commit(*current, v.url, d.secure ? -1 : current->pos);
                current->restore = false;
                d.url = d.baseUrl = v.url;
            }
            d.secure = secure;
            d.error = v.error;
            if (d.title != v.title) {
                d.title = v.title;
                if (selected) host->setTitle(current->title() + " — Ripple");
                invalidate(tabsRect());
            }
            if (!selected) return;
            if (navigation) update(true);
            else {
                if (metadata) invalidate(statusRect());
                invalidate(viewport());
            }
        };
        update();
    }
    void visit(string url, int target = -1, bool reload = false)
    {
        url = base::trim(url);
        if (url.empty() && target < 0) return;
        string shortcut = base::lower(url);
        if (shortcut == "youtube") url = youtubeHome;
        if (shortcut == "telegram" || shortcut == "tg") url = telegramHome;
        if (shortcut == "steam") url = steamHome;
        if (!url.empty() && url.find("://") == string::npos && url[0] != '/') url = "https://" + url;
        auto t = tabs[active];
        t->stop();
        focus();
        if (!t->manualZoom) {
            // Keep the web login controls reachable on a small display.
            auto height = viewport().h;
            t->zoom = web::parseUrl(url).host == "web.telegram.org" && height < 660 ? .8f : 1.f;
        }
        if (auto site = hostedUrl(url); !site.empty()) {
            openHosted(t, site, target);
            return;
        }
        if (url.empty()) {
            if (t->page) t->page->cancel.store(true);
            t->hosted.reset();
            t->page.reset();
            commit(*t, url, target);
            update();
            return;
        }
        if (!reload && page() && !t->hosted && page()->error.empty() &&
            web::urlWithoutFragment(page()->url) == web::urlWithoutFragment(url)) {
            bool hashChanged = page()->url != url;
            page()->url = url;
            commit(*t, url, target);
            ensureLayout();
            if (hashChanged) page()->dispatch("hashchange");
            update();
            return;
        }
        t->destination = url;
        t->pending = std::make_shared<Page>();
        auto pending = t->pending;
        pending->local = local;
        pending->session = t->session;
        pending->allowJS = javascript;
        pending->dark = theme().dark;
        pending->reducedMotion = theme().reduceMotion;
        pending->width = viewport().w > 32 ? viewport().w / t->zoom : 1020;
        pending->height = height() > 16 ? height() : 535;
        update();
        std::weak_ptr<int> guard = alive;
        runAsync([url, pending] { pending->load(url); },
                 [this, t, pending, guard, target] {
                     if (guard.expired() || pending->cancel.load() || t->pending != pending) return;
                     if (t->page) t->page->cancel.store(true);
                     pending->onActivity = [this, guard] {
                         if (!guard.expired()) scheduleService();
                     };
                     t->hosted.reset();
                     t->page = pending;
                     t->pending.reset();
                     commit(*t, pending->url, target);
                     if (tabs[active] == t) {
                         ensureLayout();
                         update();
                         service();
                     } else scheduleService();
                 });
    }
    void history(int d)
    {
        if (tab().pending) {
            reload();
            return;
        }
        int next = tab().pos + d;
        if (next < 0 || next >= int(tab().history.size())) return;
        visit(tab().history[next].url, next);
    }
    void reload()
    {
        if (tab().pending) {
            tab().stop();
            update();
        } else if (page())
            visit(tab().url(), tab().pos, true);
    }
    void zoom(float delta)
    {
        if (!page() || tab().pending) return;
        float fraction = tab().top / std::max(1.f, limit());
        tab().manualZoom = true;
        tab().zoom = delta ? std::clamp(tab().zoom + delta, .6f, 2.f) : 1;
        ensureLayout();
        scrollTo(fraction * limit());
        invalidate(statusRect());
    }
    void cycle(int step)
    {
        active = (active + step + int(tabs.size())) % int(tabs.size());
        ensureLayout();
        update();
        focus();
    }
    void nextMatch(int dir)
    {
        if (!page() || tab().pending || page()->found.empty()) return;
        int n = int(page()->found.size());
        match = (match + n + dir) % n;
        scrollTo(page()->found[match] - height() * .34f);
    }
    void reader()
    {
        if (!page() || tab().pending || hostedView() || !page()->error.empty()) return;
        page()->reader = !page()->reader;
        auto v = viewport();
        page()->layout(v.w / tab().zoom, v.h / tab().zoom, true);
        scrollTo(0);
        update();
    }
    void bookmark()
    {
        string url = tab().url();
        if (url.empty() || tab().pending || !page() || !page()->error.empty()) return;
        if (bookmarked())
            std::erase(favorites, url);
        else
            favorites.push_back(url);
        base::Json list = base::Json::array();
        for (auto& s : favorites)
            list.push(s);
        if (!base::writeFile(base::appDataDir("browser") + "/bookmarks.json", list.dump(), 0600))
            showError(host, "Закладки", "Не вдалося записати зміни.");
        update();
    }
    void menu()
    {
        Menu items(
            {{"Домашня сторінка", [this] { visit(homepage); }, "Alt+Home"},
             {"Відкрити HTML…", [this] { openFile(); }, "Ctrl+O"},
             {"Знайти на сторінці…", [this] { search(); }, "Ctrl+F"},
             MenuItem::line(),
             {"YouTube", [this] { visit(youtubeHome); }},
             {"Telegram Web", [this] { visit(telegramHome); }},
             {"Steam", [this] { visit(steamHome); }},
             {"Example Domain", [this] { visit("https://example.com/"); }},
             {"Історія вебу · W3C", [this] { visit("https://www.w3.org/History.html"); }},
             {"Перший вебсайт · HTTP", [this] { visit("http://info.cern.ch/hypertext/WWW/TheProject.html"); }}});
        items.items.push_back(MenuItem::line());
        if (page() && !page()->source.empty() && !tab().pending)
            items.items.emplace_back("Зберегти HTML", [this] { download(tab().url(), true); }, "Ctrl+S");
        if (transfer)
            items.items.emplace_back("Скасувати завантаження", [this] {
                if (transfer) transfer->cancelled = true;
            });
        items.items.emplace_back("Завантаження", [this] { openDownloads(); }, "Ctrl+J");
        items.items.push_back(MenuItem::line());
        if (page() && !tab().pending && page()->error.empty() && homepage != tab().url())
            items.items.emplace_back("Зробити домашньою", [this] { setHome(tab().url()); });
        if (homepage != defaultHome)
            items.items.emplace_back("Скинути домашню сторінку", [this] { setHome(defaultHome); });
        if (homepage != home) items.items.emplace_back("werte.dev онлайн", [this] { visit(home); });
        items.items.emplace_back("JavaScript", [this] { toggleJS(); });
        items.items.back().checked = javascript;
        items.items.emplace_back("Консоль JavaScript", [this] { scriptConsole(); }, "Ctrl+Shift+J");
        items.items.back().enabled = page() && !tab().pending && !hostedView();
        if (page() && !tab().pending && !page()->storageKey.empty())
            items.items.emplace_back("Видалити дані сайту…", [this] { clearSiteData(); });
        if (!favorites.empty()) items.items.push_back(MenuItem::line());
        for (auto& s : favorites)
            items.items.emplace_back(s, [this, s] { visit(s); });
        items.popup(this, {bounds().w - 240, 0});
    }
    void search()
    {
        if (!page() || tab().pending || hostedView()) return;
        askText(host, "Знайти на сторінці", "Текст", page()->find, [this](bool ok, const string& value) {
            if (!ok || !page()) return;
            page()->search(value);
            match = 0;
            if (!page()->found.empty()) scrollTo(page()->found.front() - height() * .34f);
            invalidate();
        });
    }
    void closeTab(int i)
    {
        if (tabs.size() == 1) {
            host->close();
            return;
        }
        tabs[i]->stop();
        tabs[i]->hosted.reset();
        if (tabs[i]->page) tabs[i]->page->cancel.store(true);
        tabs.erase(tabs.begin() + i);
        if (i < active || active == int(tabs.size())) active--;
        ensureLayout();
        update();
    }
    void openFile()
    {
        showFileDialog(host, {.directory = base::userDir("Documents"), .extensions = {"html", "htm"}},
                       [this](const vector<string>& files) {
                           if (!files.empty()) visit(files[0]);
                       });
    }
    void addressFocus()
    {
        host->setFocus(address->input);
        address->input->selectAll();
        address->invalidate();
    }
    void form(Element* el)
    {
        auto type = base::lower(el->attrValue("type"));
        if (el->hasAttr("disabled")) return;
        if (type == "checkbox" || type == "radio") {
            if (type == "checkbox" && el->hasAttr("checked"))
                el->removeAttr("checked");
            else {
                if (type == "radio" && el->hasAttr("name")) {
                    for (auto* n = page()->doc.firstChild; n; n = n->nextInOrder()) {
                        auto* box = n->asElement();
                        if (box && box->is(web::T_input) && box->attrValue("type") == "radio" &&
                            box->attrValue("name") == el->attrValue("name") &&
                            box->closest(web::T_form) == el->closest(web::T_form))
                            box->removeAttr("checked");
                    }
                }
                el->setAttr("checked", "");
            }
            page()->dirty = true;
            page()->dispatch("input", el);
            page()->dispatch("change", el);
            invalidate();
        } else if (el->is(web::T_button) || type == "submit") {
            auto* parent = el->closest(web::T_form);
            if (!parent || type == "button" || type == "reset" || page()->dispatch("submit", parent)) return;
            string url = page()->submit(el);
            if (!url.empty())
                visit(url);
            else
                showError(host, "Форма", "Ripple підтримує прості форми GET без паролів.");
        } else if ((type.empty() || type == "text" || type == "search" || type == "email" || type == "number" ||
                    type == "url" || type == "tel") && !el->hasAttr("readonly")) {
            auto saved = tab().page;
            auto initial = saved->values.count(el) ? saved->values[el] : string(el->attrValue("value"));
            askText(host, "Поле сторінки", string(el->attrValue("name")), initial,
                    [this, saved, el](bool ok, const string& value) {
                        if (!ok || saved != tab().page) return;
                        saved->values[el] = value;
                        saved->dispatch("input", el);
                        saved->dispatch("change", el);
                        invalidate();
                        service();
                        auto* form = el->closest(web::T_form);
                        if (!tab().pending && typeIsSearch(el) && form && !saved->dispatch("submit", form)) {
                            auto target = saved->submit(el);
                            if (!target.empty()) visit(target);
                        }
                    });
        }
    }
    static bool typeIsSearch(Element* el) { return el->attrValue("type") == "search"; }
    Hit hit(Point at)
    {
        if (!page() || tab().pending || !viewport().contains(at)) return {};
        at.x /= tab().zoom;
        at.y = (at.y - tabHeight) / tab().zoom;
        for (size_t i = page()->hits.size(); i--;)
            if (page()->hits[i].box.contains(at)) {
                const auto& result = page()->hits[i];
                if (!result.target || page()->doc.contains(result.target)) return result;
            }
        return {};
    }
    struct Tile {
        Rect box;
        string url, name;
    };
    vector<Tile> tiles() const
    {
        auto v = viewport();
        float width = std::min(680.f, v.w - 60), x = (v.w - width) / 2;
        float y = v.y + std::clamp(v.h * .31f, 64.f, 155.f);
        vector<Tile> out;
        auto add = [&](string url, string title) {
            int i = int(out.size());
            Rect box{x + i % 3 * width / 3 + 5, y + i / 3 * 82, width / 3 - 10, 72};
            if (box.bottom() > v.bottom() - 12) return;
            out.push_back({box, url, title});
        };
        for (auto& fav : favorites) {
            if (out.size() >= 6) break;
            string name = web::parseUrl(fav).host;
            add(fav, name.empty() ? base::pathName(fav) : name);
        }
        auto site = [&](const string& url, const string& name) {
            if (std::find(favorites.begin(), favorites.end(), url) == favorites.end()) add(url, name);
        };
        if (homepage != home) {
            auto name = web::parseUrl(homepage).host;
            site(homepage, name.empty() ? "Домівка · Локальна копія" : name);
        }
        site(home, "werte.dev");
        if (Endpoint(Helper::Video).port) {
            if (homepage != youtubeHome) site(youtubeHome, "YouTube");
            if (homepage != telegramHome) site(telegramHome, "Telegram Web");
            if (homepage != steamHome) site(steamHome, "Steam");
        }
        site("https://www.w3.org/History.html", "Історія вебу");
        site("http://info.cern.ch/hypertext/WWW/TheProject.html", "Перший вебсайт");
        return out;
    }
    string tileAt(Point pt) const
    {
        for (auto& t : tiles())
            if (t.box.contains(pt)) return t.url;
        return {};
    }
    void startPage(Painter& p)
    {
        auto v = viewport();
        auto cards = tiles();
        p.gradient(v, 0, theme().dark ? 0xff162335 : 0xffe5f0ff, theme().dark ? 0xff251f35 : 0xfff6f4ff);
        if (cards.empty()) return;
        auto first = cards[0].box;
        p.icon("apps/browser", {first.x - 3, first.y - 59, 48, 48});
        p.text("Ripple", {first.x + 56, first.y - 54, v.w - 160, 36}, {28, Weight::Bold}, theme().text);
        for (const auto& t : cards) {
            auto r = t.box;
            bool star = std::find(favorites.begin(), favorites.end(), t.url) != favorites.end();
            p.fill(r, 16, theme().dark ? 0x443b506a : 0xb7ffffff);
            if (hover == t.url) p.stroke(r, 16, 2, theme().accent);
            p.icon(star ? "symbols/star-filled" : "symbols/globe", {r.x + 15, r.y + 16, 18, 18},
                   theme().accentText);
            p.text(t.name, {r.x + 40, r.y + 11, r.w - 51, 26}, {14, Weight::SemiBold}, theme().text);
            p.text(t.url, {r.x + 15, r.y + 36, r.w - 30, 22}, theme().caption, theme().textSecondary);
        }
    }
    void status(Painter& p)
    {
        Rect line = statusRect();
        displayedFailures = page() ? page()->failures : 0;
        displayedPause = page() && page()->paused;
        p.fill(line, theme().toolbar);
        p.hline(0, line.y, line.w, theme().separator);
        string label;
        if (transfer)
            label = "↓   " + base::pathName(transfer->file) + "   •   " + base::humanSize(transfer->bytes.load());
        else if (tab().pending)
            label = "Завантаження   " + tab().url();
        else if (auto* y = hostedView()) {
            label = y->site + "   •   WebView2 у Windows";
            if (!y->error.empty()) label += "   •   Помилка";
            else if (y->blocked) label += "   •   Зовнішній перехід заблоковано";
            else if (y->loading) label += "   •   Завантаження…";
            else if (!y->sound) label += "   •   Без звуку";
            else if (y->audio) label += "   •   Звук у Windows";
            if (tab().zoom != 1) label += "   •   " + std::to_string(int(tab().zoom * 100 + .5f)) + "%";
        } else if (!hover.empty())
            label = hover;
        else if (page() && page()->error.empty()) {
            if (page()->status)
                label = "HTTP " + std::to_string(page()->status) + (page()->secure ? "   •   HTTPS" : "");
            else
                label = "Локальний файл";
            if (tab().zoom != 1) label += "   •   " + std::to_string(int(tab().zoom * 100 + .5f)) + "%";
            if (page()->reader) label += "   •   Режим читання";
            if (page()->scripted) {
                label += "   •   JavaScript";
                if (!page()->allowJS) label += " вимкнено";
                else if (page()->paused) label += " зупинено";
                if (page()->failures) label += "   •   Помилок " + std::to_string(page()->failures) + "  Ctrl+Shift+J";
            }
            if (!page()->find.empty()) label += "   •   Збігів: " + std::to_string(int(page()->found.size()));
        }
        if (auto* view = hostedView(); view && !view->silent && view->error.empty() && view->image) {
            auto box = soundButton();
            p.text(label, line.inset({13, 0, 172, 0}), theme().caption, theme().textSecondary);
            p.fill(box, 7, theme().content);
            p.stroke(box, 7, 1, theme().separator);
            p.icon(view->sound ? "symbols/volume-3" : "symbols/volume-mute",
                   {box.x + 9, box.y + 3, 15, 15}, theme().textSecondary);
            p.text(view->sound ? "Вимкнути звук" : "Увімкнути звук", box.inset({25, 0, 5, 0}),
                   theme().caption, theme().text, TextAlign::Center);
            return;
        }
        p.text(label, line.inset({13, 0, 100, 0}), theme().caption, theme().textSecondary);
        p.text("Ripple", line.inset({13, 0}), theme().caption.with(Weight::SemiBold), theme().textSecondary,
               TextAlign::Right);
    }

public:
    Browser(Window* w) : host(w)
    {
        focusable = true;
        clips = true;
        base::Prefs prefs("browser");
        javascript = prefs.getBool("javascript", true);
        defaultHome = prefs.get("default_home", home);
        homepage = prefs.get("homepage", defaultHome.c_str());
        if (homepage.empty()) homepage = home;
        string raw;
        base::Json saved;
        if (base::readFile(base::appDataDir("browser") + "/bookmarks.json", &raw, 65536) &&
            base::Json::parse(raw, &saved))
            favorites = saved.strings();
        auto* left = w->toolbarLeft();
        backBtn = left->add<Button>(Icon("symbols/chevron-left"), "Назад", [this] { history(-1); });
        nextBtn = left->add<Button>(Icon("symbols/chevron-right"), "Вперед", [this] { history(1); });
        left->add<Button>(Icon("symbols/home"), "Домівка", [this] { visit(homepage); });
        reloadBtn = left->add<Button>(Icon("symbols/refresh"), "Оновити", [this] { reload(); });
        address = w->toolbarCenter()->add<Location>();
        address->input->onSubmit = [this](const string& s) { visit(s); };
        address->input->onCancel = [this] {
            focus();
            update();
        };
        address->input->onEnd = [this] { address->invalidate(); };
        auto* right = w->toolbarRight();
        readerBtn = right->add<Button>(Icon("symbols/view-list"), "Режим читання", [this] { reader(); });
        bookmarkBtn = right->add<Button>(Icon("symbols/star"), "Закладка", [this] { bookmark(); });
        right->add<Button>(Icon("symbols/more"), "Меню", [this] { menu(); });
        w->addShortcut("Ctrl+L", [this] { addressFocus(); });
        w->addShortcut("Ctrl+R", [this] { reload(); });
        w->addShortcut("F5", [this] { reload(); });
        w->addShortcut("Ctrl+T", [this] { addTab(""); });
        w->addShortcut("Ctrl+Tab", [this] { cycle(1); });
        w->addShortcut("Ctrl+Shift+Tab", [this] { cycle(-1); });
        w->addShortcut("Ctrl+G", [this] { nextMatch(1); });
        w->addShortcut("Ctrl+Shift+G", [this] { nextMatch(-1); });
        w->addShortcut("Ctrl+=", [this] { zoom(.1f); });
        w->addShortcut("Ctrl++", [this] { zoom(.1f); });
        w->addShortcut("Ctrl+-", [this] { zoom(-.1f); });
        w->addShortcut("Ctrl+0", [this] { zoom(0); });
        w->addShortcut("Ctrl+W", [this] { closeTab(active); });
        w->addShortcut("Ctrl+F", [this] { search(); });
        w->addShortcut("Ctrl+O", [this] { openFile(); });
        w->addShortcut("Ctrl+Shift+J", [this] { scriptConsole(); });
        w->addShortcut("Ctrl+J", [this] { openDownloads(); });
        w->addShortcut("Ctrl+S", [this] { download(tab().url(), true); });
        w->addShortcut("Ctrl+D", [this] { bookmark(); });
        w->addShortcut("Alt+Left", [this] { history(-1); });
        w->addShortcut("Alt+Right", [this] { history(1); });
        w->addShortcut("Alt+Home", [this] { visit(homepage); });
        Application::get().setMenus(
            {{"Сторінка", vector<MenuItem>{{"Нова вкладка", [this] { addTab(""); }, "Ctrl+T"},
                                           {"Відкрити файл…", [this] { openFile(); }, "Ctrl+O"},
                                           {"Перейти до адреси", [this] { addressFocus(); }, "Ctrl+L"},
                                           {"Пошук…", [this] { search(); }, "Ctrl+F"},
                                           {"Наступний збіг", [this] { nextMatch(1); }, "Ctrl+G"},
                                           {"Режим читання", [this] { reader(); }},
                                           {"Збільшити", [this] { zoom(.1f); }, "Ctrl++"},
                                           {"Зменшити", [this] { zoom(-.1f); }, "Ctrl+-"},
                                           {"Справжній розмір", [this] { zoom(0); }, "Ctrl+0"},
                                           {"Закрити вкладку", [this] { closeTab(active); }, "Ctrl+W"}}},
             {"Перехід", vector<MenuItem>{{"Назад", [this] { history(-1); }},
                                          {"Вперед", [this] { history(1); }},
                                          {"Домівка", [this] { visit(homepage); }}}}});
    }
    ~Browser() override
    {
        alive.reset();
        if (notifications) unwatchFd(notifications);
        if (scriptTimer) stopTimer(scriptTimer);
        local->flush();
        if (timer) stopTimer(timer);
        if (transfer) transfer->cancelled = true;
        for (auto& t : tabs) {
            t->stop();
            if (t->page) t->page->cancel.store(true);
        }
    }
    void openHome() { addTab(homepage); }
    void addTab(const string& url)
    {
        if (tabs.size() >= 8) {
            showError(host, "Ripple", "Закрийте одну з восьми вкладок.");
            return;
        }
        active = int(tabs.size());
        tabs.push_back(std::make_shared<Tab>());
        if (url.empty()) {
            commit(tab(), "", -1);
            update();
            addressFocus();
        } else
            visit(url);
    }
    void arrange() override
    {
        if (!tabs.empty()) ensureLayout();
    }
    void paintTabs(Painter& p)
    {
        p.fill(tabsRect(), theme().sidebar);
        for (int i = 0; i < int(tabs.size()); i++) {
            Rect r = header(i);
            if (i == active) p.fill(r, 10, theme().content);
            p.text(tabs[i]->title(), r.inset({12, 0, 25, 0}), {13, Weight::Medium},
                   i == active ? theme().text : theme().textSecondary);
            p.icon("symbols/close", {r.right() - 21, r.y + 7, 14, 14}, theme().textSecondary);
        }
        p.icon("symbols/plus", {header(int(tabs.size())).x + 7, 9, 18, 18});
    }
    void paintViewport(Painter& p, Rect v)
    {
        if (auto* view = hostedView(); view && view->error.empty()) {
            if (view->image) p.image(view->image, v);
            else {
                p.fill(v, theme().content);
                p.text("Завантаження " + view->site + "…", v, theme().title, theme().text, TextAlign::Center);
            }
            return;
        }
        // Page::paint covers the viewport with its own opaque background.
        if (tab().pending || !page() || !page()->error.empty()) p.fill(v, theme().content);
        if (!page() && !tab().pending) {
            startPage(p);
        } else if (!tab().pending && page() && page()->error.empty()) {
            ensureLayout();
            if (!page()->tree || page()->width != v.w / tab().zoom || page()->height != v.h / tab().zoom)
                p.fill(v, theme().content);
            p.save();
            p.clip(v);
            p.translate(0, v.y);
            p.scale(tab().zoom);
            page()->paint(p, tab().top);
            p.restore();
            if (limit() > 0) {
                p.fill(thumb(), 4, 0x922f446b);
                p.stroke(thumb(), 4, 1, 0x60ffffff);
            }
        } else {
            bool loading = bool(tab().pending);
            auto r = v.centered({48, 48}).offset(0, -60);
            p.icon(loading ? "symbols/globe" : "symbols/warning", r, theme().accentText);
            p.text(loading ? "Завантаження…" : "Не вдалося завантажити сторінку", v, theme().title, theme().text,
                   TextAlign::Center);
            p.textBox(loading ? tab().url() : (page() ? page()->error : "Завантаження зупинено"),
                      {44, v.center().y + 27, v.w - 88, 90}, theme().body, theme().textSecondary,
                      TextAlign::Center, 4);
        }
        if (tab().pending) p.fill({0, v.y, v.w, 2}, theme().accent);
    }
    void paint(Painter& p) override
    {
        if (tabs.empty()) return;
        if (p.visible(tabsRect())) paintTabs(p);
        if (p.visible(viewport())) paintViewport(p, viewport());
        if (p.visible(statusRect())) status(p);
    }
    bool mouseDown(const MouseEvent& e) override
    {
        if (e.button == 4 || e.button == 5) {
            history(e.button == 4 ? -1 : 1);
            return true;
        }
        if (e.pos.y < tabHeight) {
            for (int i = 0; i < int(tabs.size()); i++)
                if (header(i).contains(e.pos)) {
                    if (e.pos.x >= header(i).right() - 25 || e.button == 3)
                        closeTab(i);
                    else {
                        active = i;
                        ensureLayout();
                        update();
                    }
                    return true;
                }
            if (header(int(tabs.size())).inset({0, 0, header(0).w - 33, 0}).contains(e.pos)) {
                addTab("");
            }
            return true;
        }
        if (!page() && !tab().pending) {
            auto url = tileAt(e.pos);
            if (!url.empty()) visit(url);
            return true;
        }
        if (auto* view = hostedView(); view && !view->silent && soundButton().contains(e.pos)) {
            if (e.button == 1 && e.clicks == 1) {
                view->toggleSound();
                invalidate(statusRect());
            }
            return true;
        }
        if (limit() > 0 && e.pos.x > bounds().w - 15) {
            dragging = true;
            grab = thumb().contains(e.pos) ? e.pos.y - thumb().y : thumb().h / 2;
            mouseDrag(e);
            return true;
        }
        if (!page() || tab().pending || !viewport().contains(e.pos)) return true;
        focus();
        pressedPage = tab().page;
        if (auto* view = hostedView()) {
            if (e.button == 1) view->pointer("down", e.pos, e.clicks);
            return true;
        }
        pressed = hit(e.pos);
        if (e.button == 1) {
            pointer("pointerdown", e, pressed.target, true);
            if (!pointer("mousedown", e, pressed.target, true)) {
                if (page()->focused && page()->focused != pressed.target) page()->dispatch("blur", page()->focused);
                page()->focused = pressed.input ? pressed.input : pressed.target;
                if (page()->focused) page()->dispatch("focus", page()->focused);
            }
            service();
        }
        return true;
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if (dragging && limit() > 0)
            scrollTo((e.pos.y - viewport().y - 3 - grab) * limit() / std::max(1.f, viewport().h - 6 - thumb().h));
        else if (page() && page() == pressedPage.lock().get()) {
            if (auto* view = hostedView()) {
                view->pointer("move", e.pos, 1);
                return;
            }
            auto target = hit(e.pos);
            pointer("pointermove", e, target.target, true);
            pointer("mousemove", e, target.target, true);
            service();
        }
    }
    void mouseUp(const MouseEvent& e) override
    {
        dragging = false;
        auto doc = pressedPage.lock();
        pressedPage.reset();
        if (auto* view = hostedView(); view && doc && page() == doc.get()) {
            if (e.button == 1) view->pointer("up", e.pos, e.clicks);
            return;
        }
        if (!doc || page() != doc.get() || tab().pending || !viewport().contains(e.pos)) return;
        auto target = hit(e.pos);
        if (e.button == 1) {
            pointer("pointerup", e, target.target);
            pointer("mouseup", e, target.target);
        }
        bool same = target.target == pressed.target || (target.input && target.input == pressed.input) ||
                    (!target.url.empty() && target.url == pressed.url);
        if (!same) return;
        bool handled = e.button == 1 && pointer("click", e, target.target);
        if (e.button == 1 && e.clicks == 2) pointer("dblclick", e, target.target);
        service();
        if (handled || tab().pending || page() != doc.get() || (target.target && !doc->doc.contains(target.target)))
            return;
        if (target.input && e.button == 1)
            form(target.input);
        else if (!target.url.empty()) {
            if (e.mods.ctrl || e.button == 3)
                addTab(target.url);
            else
                visit(target.url);
        }
    }
    bool contextMenuAt(Point pt) override
    {
        auto target = hit(pt);
        Menu m;
        if (!target.url.empty()) {
            m.items.emplace_back("Відкрити в новій вкладці", [this, target] { addTab(target.url); });
            m.items.emplace_back("Зберегти за посиланням", [this, target] { download(target.url); });
            m.items.emplace_back("Скопіювати адресу", [target] { clipboard::setText(target.url); });
        } else {
            m.items.emplace_back("Назад", [this] { history(-1); });
            m.items.emplace_back("Оновити", [this] { reload(); });
            if (!hostedView()) m.items.emplace_back("Режим читання", [this] { reader(); });
        }
        m.popup(this, pt);
        return true;
    }
    void mouseMove(const MouseEvent& e) override
    {
        if (auto* view = hostedView()) {
            if (viewport().contains(e.pos)) view->pointer("move", e.pos, 0);
            return;
        }
        auto target = hit(e.pos);
        pointer("pointermove", e, target.target);
        pointer("mousemove", e, target.target);
        string next = page() ? target.url : tileAt(e.pos);
        if (next == hover) return;
        hover = next;
        if (page()) page()->hover = hover;
        invalidate();
    }
    void mouseLeave() override
    {
        if (hover.empty()) return;
        hover.clear();
        if (page()) page()->hover.clear();
        invalidate();
    }
    Cursor cursorAt(Point pt) override
    {
        if (auto* view = hostedView(); view && !view->silent && view->image && soundButton().contains(pt))
            return Cursor::Hand;
        auto target = hit(pt);
        bool clickable = target.target && (target.target->hasAttr("onclick") || target.target->attrValue("role") == "button");
        return clickable || target.input || !target.url.empty() || (!page() && !tileAt(pt).empty()) || pt.y < tabHeight
                   ? Cursor::Hand
                   : Cursor::Arrow;
    }
    bool scroll(const ScrollEvent& e) override
    {
        if (tab().pending) return true;
        if (e.mods.ctrl && e.dy)
            zoom(e.dy < 0 ? .1f : -.1f);
        else if (auto* view = hostedView())
            view->pointer("wheel", e.pos, int(e.dy * 20)); // MiniKit wheel lines to CSS pixels
        else
            scrollTo(tab().top + e.dy / tab().zoom);
        return true;
    }
    void keyUp(const KeyEvent& e) override { keyboard("keyup", e); }
    bool keyDown(const KeyEvent& e) override
    {
        if (auto* view = hostedView(); view && !address->input->focused() && e.is(KEY_A, {.ctrl = true})) {
            view->key("SelectAll", true, false);
            view->key("SelectAll", false, false);
            return true;
        }
        if (hostedView() && !address->input->focused() && e.mods.ctrl && e.base == 'v') {
            std::weak_ptr<HostedView> target = tab().hosted;
            clipboard::getText([target](string value) {
                if (auto view = target.lock(); view && view->active) view->paste(std::move(value));
            });
            return true;
        }
        if (keyboard("keydown", e)) return true;
        if (tab().pending && e.code != KEY_ESC) return false;
        if (e.mods.alt || e.mods.ctrl || e.mods.super) return false;
        switch (e.code) {
        case KEY_HOME:
            scrollTo(0);
            break;
        case KEY_END:
            scrollTo(limit());
            break;
        case KEY_UP:
            scrollTo(tab().top - 44);
            break;
        case KEY_DOWN:
            scrollTo(tab().top + 44);
            break;
        case KEY_PAGEUP:
            scrollTo(tab().top - height() + 38);
            break;
        case KEY_SPACE:
        case KEY_PAGEDOWN:
            scrollTo(tab().top + height() - 38);
            break;
        case KEY_ESC:
            if (tab().pending)
                reload();
            else if (page()) {
                page()->search("");
                invalidate();
            }
            break;
        default:
            return false;
        }
        return true;
    }
};
}
void start(Application& app)
{
    auto screen = app.workArea();
    WindowOptions options;
    options.style = WindowStyle::Unified;
    options.size = {std::min(1020.f, screen.w - 44), std::min(650.f, screen.h - 30)};
    options.minSize = {590, 320};
    options.title = "Ripple";
    options.autosave = "browser";
    auto* window = Window::create(options);
    auto* browser = window->setContent<Browser>(window);
    auto show = [window, browser](const vector<string>& urls) {
        if (urls.empty()) browser->openHome();
        for (auto& url : urls)
            browser->addTab(url);
        window->show();
        window->activate();
        window->setFocus(browser);
    };
    app.onLaunch = [show] { show({}); };
    app.onOpen = show;
    app.onActivate = [window] { window->activate(); };
}
}
int main(int argc, char** argv)
{
    mk::Application app("browser", argc, argv);
    ripple::start(app);
    return app.run();
}
