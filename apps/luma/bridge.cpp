// One packet per request, local to the logged-in user. Clients can ask the
// shell to launch an installed bundle, never choose a binary or environment.
#include "desktop.h"
#include <luma/session.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <ctime>

namespace luma
{
namespace
{
using base::Json;
struct Client {
    int watch;
    pid_t pid;
    unsigned sequence;
};
std::map<int, Client> clients;
unsigned nextSequence = 0;
int listener = -1, listenerWatch = -1;
string path;
time_t since = 0;
Window* toast = nullptr;
int dismissTimer = 0;

bool sendPacket(int fd, const Json& obj)
{
    auto data = obj.dump();
    return send(fd, data.data(), data.size(), MSG_DONTWAIT | MSG_NOSIGNAL) == ssize_t(data.size());
}
void hideToast()
{
    if (dismissTimer) stopTimer(dismissTimer);
    dismissTimer = 0;
    if (toast) toast->destroy();
    toast = nullptr;
}
class Card final : public View
{
    int fd;
    unsigned sequence;
    std::function<void(string)> localAction;
    string id, title, body, app, icon;
    vector<std::pair<string, string>> actions;
    Rect closeBox() const { return {bounds().w - 35, 6, 29, 29}; }
    Rect button(int i) const
    {
        float size = (bounds().w - 78) / actions.size();
        return {66 + i * size, 78, size - 5, 27};
    }

public:
    Card(int f, const Json& msg, std::function<void(string)> local)
        : fd(f), sequence(f < 0 ? 0 : clients[f].sequence), localAction(std::move(local))
    {
        id = msg["id"].asString();
        title = msg["title"].asString();
        body = msg["body"].asString();
        if (localAction) icon = "symbols/screenshot";
        for (auto& a : shell::apps())
            if (f >= 0 && a.pid == clients[f].pid) {
                app = a.id;
                if (auto* info = installedApp(app)) icon = info->icon;
                break;
            }
        for (auto& action : msg["actions"].items()) {
            string key = action["id"].asString(), label = action["title"].asString();
            if (!key.empty() && !label.empty()) actions.emplace_back(key, label);
            if (actions.size() == 2) break;
        }
        cursor = Cursor::Hand;
    }
    float height() const { return actions.empty() ? 86 : 118; }
    void paint(Painter& p) override
    {
        p.icon(icon.empty() ? "apps/generic-app" : icon, {12, 15, 46, 46});
        p.icon("symbols/close", closeBox().inset(7), theme().textSecondary);
        p.text(title, {66, 10, bounds().w - 102, 23}, {15, Weight::SemiBold}, theme().text);
        p.textBox(body, {66, 34, bounds().w - 84, 40}, theme().body, theme().textSecondary, TextAlign::Left, 2);
        for (int i = 0; i < int(actions.size()); i++) {
            Rect r = button(i);
            p.fill(r, 12, theme().dark ? 0x44ffffff : 0x16000000);
            p.text(actions[i].second, r, theme().bodyStrong, theme().text, TextAlign::Center);
        }
    }
    bool mouseDown(const MouseEvent& e) override
    {
        if (closeBox().contains(e.pos)) {
            hideToast();
            return true;
        }
        string key;
        for (int i = 0; i < int(actions.size()); i++)
            if (button(i).contains(e.pos)) key = actions[i].first;
        if (localAction) {
            auto action = localAction;
            hideToast();
            action(key);
            return true;
        }
        auto peer = clients.find(fd);
        if (peer != clients.end() && peer->second.sequence == sequence)
            sendPacket(fd, Json::object({{"type", "activated"}, {"id", id}, {"action", key}}));
        if (key.empty())
            if (auto* a = running(app)) shell::appAction(a->client, LUMA_APP_ACTIVATE);
        hideToast();
        return true;
    }
};
void notify(int fd, const Json& request, std::function<void(string)> action = {})
{
    if (request["title"].asString().empty()) return;
    hideToast();
    Rect frame{ui.screen.w - 386, 44, 368, 118};
    toast = shell::createSurface(LUMA_KIND_NOTIFICATION, frame, "Сповіщення");
    auto* view = toast->setContent<Card>(fd, request, std::move(action));
    frame.h = view->height();
    shell::moveSurface(toast, frame);
    shell::setMaterials(toast, {{{0, 0, frame.w, frame.h}, 22, LUMA_MATERIAL_HUD}});
    toast->show();
    dismissTimer = startTimer(request["urgent"].asBool() ? 10000 : 5200, false, hideToast);
}
void disconnect(int fd)
{
    auto it = clients.find(fd);
    if (it == clients.end()) return;
    unwatchFd(it->second.watch);
    clients.erase(it);
    close(fd);
}
Json result(const Json& msg)
{
    auto type = msg["type"].asString();
    if (type == "status")
        return Json::object({{"ok", true}, {"user", base::currentUser().name}, {"since", since}});
    if (type == "launch" && msg["files"].size() <= 128) {
        auto op = dispatch(msg["app"].asString(), msg["files"].strings());
        return Json::object({{"ok", op.ok}, {"pid", op.pid}, {"error", op.error}});
    }
    if (type == "show") {
        auto item = msg["what"].asString();
        if (item == "launcher" || item == "search")
            toggleLauncher();
        else if (item == "start")
            toggleStart();
        else if (item == "run")
            showRun();
        else if (item == "calendar")
            showCalendar();
        else if (item == "control")
            showControls();
        else if (item == "about")
            showAboutSystem();
        else if (item == "power")
            power(false);
        else
            return Json::object({{"ok", false}, {"error", "Невідома панель"}});
        return Json::object({{"ok", true}});
    }
    return Json::object({{"ok", false}, {"error", "Невідома дія"}});
}
void receive(int fd)
{
    if (!clients.count(fd)) return;
    string data(65537, '\0');
    auto n = recv(fd, data.data(), data.size(), MSG_DONTWAIT);
    if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
    Json msg;
    if (n <= 0 || size_t(n) >= data.size() || !Json::parse(std::string_view(data.data(), n), &msg) ||
        !msg.isObject()) {
        disconnect(fd);
        return;
    }
    if (msg["type"].asString() == "notify")
        notify(fd, msg);
    else {
        sendPacket(fd, result(msg));
        disconnect(fd);
    }
}
void incoming()
{
    int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (fd < 0) return;
    ucred who{};
    socklen_t length = sizeof(who);
    if (clients.size() >= 32 || getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &who, &length) != 0 ||
        length != sizeof(who) || (who.uid != geteuid() && who.uid != 0) || who.pid == getpid()) {
        close(fd);
        return;
    }
    clients.emplace(fd, Client{watchFd(fd, true, false, [fd] { receive(fd); }), who.pid, ++nextSequence});
}
}
void dismissToast()
{
    hideToast();
}
void screenshotToast(const string& file)
{
    Json buttons = Json::array();
    if (installedApp("paint")) buttons.push(Json::object({{"id", "edit"}, {"title", "Змінити"}}));
    buttons.push(Json::object({{"id", "folder"}, {"title", "Відкрити папку"}}));
    notify(-1, Json::object({{"title", "Знімок збережено й скопійовано"},
                             {"body", base::pathName(file)}, {"actions", buttons}}),
           [file](string action) {
               if (action == "edit") launch("paint", {file});
               else if (action == "folder") open(base::pathParent(file));
               else open(file);
           });
}
void startBridge()
{
    since = time(nullptr);
    path = base::format(LUMA_SHELL_SOCKET_FORMAT, unsigned(getuid()));
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) return;
    memcpy(address.sun_path, path.c_str(), path.size() + 1);
    listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (listener < 0) return;
    unlink(path.c_str());
    if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0 ||
        chmod(path.c_str(), 0600) < 0 || listen(listener, 16) < 0) {
        close(listener);
        listener = -1;
        return;
    }
    listenerWatch = watchFd(listener, true, false, incoming);
}
void stopBridge()
{
    if (listener < 0) return;
    hideToast();
    while (!clients.empty())
        disconnect(clients.begin()->first);
    unwatchFd(listenerWatch);
    close(listener);
    listener = -1;
    unlink(path.c_str());
}
}
