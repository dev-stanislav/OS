// Describes the user interface to tests and assistive programs.
//
// Every application listens on /Temporary/run/ui-<pid>.sock.  A connection is
// answered with one JSON object: the windows, front to back, with their views as
// a tree (roles, texts, states, rectangles in screen pixels).  Nothing can be
// changed this way.  The answer contains what is on the screen, so only root may
// always ask; other programs of the same user need the setting "inspect" of the
// domain "accessibility".
#include <minikit/window.h>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "../core/loop.h"
#include "private.h"

namespace mk {

namespace {

int listener = -1, listenerWatch = 0;

std::string socketPath() { return base::rootPath("/Temporary/run/ui-" + std::to_string(getpid()) + ".sock"); }

Rect overlap(Rect a, Rect b)
{
    float x = std::max(a.x, b.x), y = std::max(a.y, b.y);
    return {x, y, std::max(0.0f, std::min(a.right(), b.right()) - x), std::max(0.0f, std::min(a.bottom(), b.bottom()) - y)};
}

class Describer {
public:
    explicit Describer(const Window::Private& window)
        : window_(window), scale_(window.window->scale()), left_(static_cast<float>(window.screenRect.x)),
          top_(static_cast<float>(window.screenRect.y)) {}

    base::Json describe()
    {
        base::Json out = base::Json::object();
        out.set("title", window_.window->title());
        out.set("active", window_.window->isActive());
        if (window_.state & LUMA_STATE_MINIMIZED) out.set("minimized", true);
        View* root = window_.root.get();
        Rect all = root ? root->bounds() : Rect();
        out.set("rect", pixels(all));
        std::vector<base::Json> views;
        if (root) walk(*root, all, &views);
        out.set("views", base::Json::array(std::move(views)));
        return out;
    }

private:
    base::Json pixels(Rect r) const
    {
        base::Json out = base::Json::array();
        float x0 = std::round(left_ + r.x * scale_), y0 = std::round(top_ + r.y * scale_);
        for (float v : {x0, y0, std::round(left_ + r.right() * scale_) - x0, std::round(top_ + r.bottom() * scale_) - y0})
            out.push(static_cast<int>(v));
        return out;
    }
    // "rect" is the place, "shown" the part that is not scrolled out of sight.
    void place(base::Json* node, Rect r, Rect clip) const
    {
        node->set("rect", pixels(r));
        Rect shown = overlap(r, clip);
        if (shown.empty()) node->set("hidden", true);
        else if (shown.w < r.w - 0.5f || shown.h < r.h - 0.5f) node->set("shown", pixels(shown));
    }
    void walk(const View& view, Rect clip, std::vector<base::Json>* out) const
    {
        if (!view.visible() || view.opacity() <= 0.01f) return;
        Rect r = view.frameInWindow();
        Rect inside = view.clips ? overlap(r, clip) : clip;
        std::vector<base::Json> children;
        for (const View::Part& part : view.accessibleParts()) {
            base::Json node = base::Json::object();
            node.set("role", part.role);
            node.set("text", part.text);
            place(&node, part.rect.offset(r.x, r.y), overlap(r, clip));
            if (part.selected) node.set("selected", true);
            if (!part.enabled || !view.enabled()) node.set("enabled", false);
            children.push_back(std::move(node));
        }
        for (const std::unique_ptr<View>& child : view.children()) walk(*child, inside, &children);

        std::string text = view.accessibleText(), value = view.accessibleValue();
        const char* role = view.role();
        // Views which only group others would make the tree unreadable.
        if ((!*role || (!strcmp(role, "text") && text.empty())) && view.name.empty()) {
            for (base::Json& child : children) out->push_back(std::move(child));
            return;
        }
        base::Json node = base::Json::object();
        node.set("role", *role ? role : "group");
        if (!text.empty()) node.set("text", text);
        if (!view.name.empty() && view.name != text) node.set("name", view.name);
        if (!value.empty()) node.set("value", value);
        place(&node, r, clip);
        if (!view.enabled()) node.set("enabled", false);
        if (view.focused()) node.set("focused", true);
        if (!children.empty()) node.set("views", base::Json::array(std::move(children)));
        out->push_back(std::move(node));
    }

    const Window::Private& window_;
    float scale_, left_, top_;
};

std::string describeAll()
{
    Application::Private* app = appPrivate();
    base::Json out = base::Json::object();
    out.set("pid", static_cast<int>(getpid()));
    out.set("app", app ? app->id : "");
    std::vector<base::Json> windows;
    for (Window* w : allWindows())
        if (w->d->shown && !w->d->closing) windows.push_back(Describer(*w->d).describe());
    out.set("windows", base::Json::array(std::move(windows)));
    return out.dump();
}

bool mayAsk(int fd)
{
    struct ucred who;
    socklen_t length = sizeof(who);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &who, &length) != 0) return false;
    if (who.uid == 0) return true;
    return who.uid == geteuid() && base::Prefs("accessibility").getBool("inspect", false);
}

void answer()
{
    int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
    if (fd < 0) return;
    if (!mayAsk(fd)) {
        close(fd);
        return;
    }
    // Nobody can stop the application by not reading the answer.
    struct timeval limit = {2, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
    auto text = std::make_shared<std::string>(describeAll());
    runAsync([fd, text] {
        for (size_t done = 0; done < text->size();) {
            ssize_t n = send(fd, text->data() + done, text->size() - done, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            done += static_cast<size_t>(n);
        }
        close(fd);
    });
}

}  // namespace

std::string describeWindow(const Window& window) { return Describer(*window.d).describe().dump(); }

void startInspector()
{
    sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    std::string path = socketPath();
    if (listener >= 0 || path.size() >= sizeof(address.sun_path)) return;
    memcpy(address.sun_path, path.c_str(), path.size() + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return;
    unlink(path.c_str());               // of an earlier process with this number
    if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(fd, 4) != 0) {
        close(fd);                      // not fatal: the interface just cannot be described
        return;
    }
    listener = fd;
    listenerWatch = EventLoop::get().watch(fd, true, false, answer);
}
void stopInspector()
{
    if (listener < 0) return;
    EventLoop::get().unwatch(listenerWatch);
    close(listener);
    listener = -1;
    unlink(socketPath().c_str());
}

}  // namespace mk
