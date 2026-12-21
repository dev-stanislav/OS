// Clients of the authorisation service and of the desktop shell.
#include <base/files.h>
#include <base/json.h>
#include <base/strings.h>
#include <base/system.h>

#include <luma/session.h>
#include <minios/socket.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>

#include "internal.h"

namespace base {

constexpr size_t kMaxAnswer = 128 << 10;

// --- authd ------------------------------------------------------------------------

AdminConnection::AdminConnection() : fd_(detail::connectUnix(rootPath(AUTHD_SOCKET), SOCK_SEQPACKET)) {}
AdminConnection::~AdminConnection()
{
    if (fd_ >= 0) close(fd_);
}

Json AdminConnection::request(const Json& message, int timeoutMs, const std::function<void(const Json&)>& onProgress)
{
    auto failed = [&](const std::string& text) {
        if (fd_ >= 0) close(fd_);           // a late answer must not reach the next request
        fd_ = -1;
        Json answer = Json::object();
        answer.set("ok", false);
        answer.set("error", text);
        answer.set("code", "failed");
        return answer;
    };
    if (fd_ < 0) return failed(tr("The authorisation service is not running."));
    std::string text = message.dump();
    ssize_t sent = send(fd_, text.data(), text.size(), MSG_NOSIGNAL);
    bool complete = sent == static_cast<ssize_t>(text.size());
    int error = errno;
    wipe(&text);                            // it may hold a password
    if (!complete) return failed(errorText(error));

    uint64_t deadline = nowMs() + static_cast<uint64_t>(timeoutMs > 0 ? timeoutMs : 0);
    for (;;) {
        uint64_t now = nowMs();
        int left = timeoutMs <= 0 ? -1 : deadline > now ? static_cast<int>(deadline - now) : 0;
        int ready = detail::waitReadable(fd_, left);
        if (ready == 0) return failed(errorText(ETIMEDOUT));
        Json answer;
        if (ready < 0 || !detail::receivePacket(fd_, &text, kMaxAnswer)) return failed(errorText(errno));
        if (!Json::parse(text, &answer) || !answer.isObject()) return failed(tr("The answer was not understood."));
        if (answer.has("ok")) {
            // authd speaks English; its texts are in the system catalogue.
            if (answer["error"].isString()) answer.set("error", tr(answer["error"].asString().c_str()));
            return answer;
        }
        if (onProgress) onProgress(answer);
    }
}

// --- Notifications -------------------------------------------------------------------
namespace {
pthread_mutex_t shellMutex = PTHREAD_MUTEX_INITIALIZER;
int shellFd = -1;
}  // namespace

bool postNotification(const std::string& appId, const Notification& n)
{
    Json message = Json::object(), actions = Json::array();
    for (const auto& [id, title] : n.actions) {
        Json action = Json::object();
        action.set("id", id);
        action.set("title", title);
        actions.push(action);
    }
    message.set("type", "notify");
    message.set("app", appId);
    message.set("id", n.id);
    message.set("title", n.title);
    message.set("body", n.body);
    message.set("icon", n.icon);
    message.set("actions", actions);
    message.set("sound", n.sound);
    message.set("urgent", n.urgent);
    std::string text = message.dump();

    detail::Lock lock(&shellMutex);
    for (int attempt = 0; attempt < 2; attempt++) {
        bool reused = shellFd >= 0;
        if (!reused)
            shellFd = detail::connectUnix(rootPath(format(LUMA_SHELL_SOCKET_FORMAT, static_cast<unsigned>(getuid()))),
                                          SOCK_SEQPACKET);
        if (shellFd < 0) return false;
        if (send(shellFd, text.data(), text.size(), MSG_NOSIGNAL | MSG_DONTWAIT) == static_cast<ssize_t>(text.size()))
            return true;
        if (errno == EAGAIN || errno == EMSGSIZE) return false;
        close(shellFd);                     // the shell was restarted: once more
        shellFd = -1;
        if (!reused) return false;
    }
    return false;
}

int notificationFd()
{
    detail::Lock lock(&shellMutex);
    return shellFd;
}

bool nextNotificationAction(std::string* id, std::string* action)
{
    detail::Lock lock(&shellMutex);
    std::string text;
    while (shellFd >= 0 && detail::waitReadable(shellFd, 0) > 0) {
        if (!detail::receivePacket(shellFd, &text, 65536)) {
            if (errno == EMSGSIZE) continue;
            close(shellFd);
            shellFd = -1;
            break;
        }
        Json message;
        if (!Json::parse(text, &message) || message["type"].asString() != "activated") continue;
        *id = message["id"].asString();
        *action = message["action"].asString();
        return true;
    }
    return false;
}

}  // namespace base
