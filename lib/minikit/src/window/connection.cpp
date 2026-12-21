#include "connection.h"

#include <base/files.h>
#include <base/strings.h>
#include <minios.h>

#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>

#include "../core/loop.h"

namespace mk {

bool Connection::open()
{
    const char* display = getenv("LUMA_DISPLAY");
    std::string path = display && *display ? display : base::rootPath(LUMA_SOCKET);
    struct sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) {
        errno = ENAMETOOLONG;
        return false;
    }
    memcpy(address.sun_path, path.c_str(), path.size() + 1);
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    if (connect(fd, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) < 0 ||
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK) < 0) {
        int error = errno;
        ::close(fd);
        errno = error;
        return false;
    }
    fd_ = fd;
    buffer_.resize(LUMA_MAX_MESSAGE);
    watch_ = EventLoop::get().watch(fd_, true, false, [this] { ready(); });
    return true;
}

void Connection::close()
{
    if (fd_ < 0) return;
    EventLoop::get().unwatch(watch_);
    ::close(fd_);
    fd_ = -1;
    for (Packet& p : queue_)
        if (p.fd >= 0) ::close(p.fd);
    queue_.clear();
}

void Connection::lost(const char* reason)
{
    if (fd_ < 0) return;
    close();
    if (onLost) onLost(reason);
}

int Connection::sendNow(const void* data, size_t size, int fd)
{
    struct iovec part = {const_cast<void*>(data), size};
    struct msghdr m = {};
    m.msg_iov = &part;
    m.msg_iovlen = 1;
    alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
    if (fd >= 0) {
        m.msg_control = control;
        m.msg_controllen = sizeof(control);
        struct cmsghdr* c = CMSG_FIRSTHDR(&m);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &fd, sizeof(int));
    }
    for (;;) {
        if (sendmsg(fd_, &m, MSG_NOSIGNAL) >= 0) return 1;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) return 0;
        return -1;
    }
}

void Connection::send(const void* data, size_t size, int fd)
{
    if (fd_ < 0 || size > LUMA_MAX_MESSAGE) return;
    if (queue_.empty()) {
        int result = sendNow(data, size, fd);
        if (result != 0) {
            // Reported by the next read, so that callers are never re-entered.
            return;
        }
        EventLoop::get().setWatch(watch_, true, true);
    }
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    queue_.push_back({std::vector<uint8_t>(bytes, bytes + size), fd >= 0 ? fcntl(fd, F_DUPFD_CLOEXEC, 0) : -1});
}

void Connection::send(const void* fixed, size_t fixedSize, const void* tail, size_t tailSize, int fd)
{
    if (tailSize > LUMA_MAX_MESSAGE - fixedSize) return;
    std::vector<uint8_t> all(fixedSize + tailSize);
    memcpy(all.data(), fixed, fixedSize);
    if (tailSize) memcpy(all.data() + fixedSize, tail, tailSize);
    send(all.data(), all.size(), fd);
}

bool Connection::flush()
{
    size_t done = 0;
    while (done < queue_.size()) {
        int result = sendNow(queue_[done].bytes.data(), queue_[done].bytes.size(), queue_[done].fd);
        if (result == 0) break;
        if (queue_[done].fd >= 0) ::close(queue_[done].fd);
        done++;
        if (result < 0) break;
    }
    queue_.erase(queue_.begin(), queue_.begin() + static_cast<ptrdiff_t>(done));
    if (queue_.empty() && fd_ >= 0) EventLoop::get().setWatch(watch_, true, false);
    return queue_.empty();
}

void Connection::ready()
{
    if (!queue_.empty()) flush();
    // A limited number of messages, so that timers and drawing get their turn.
    for (int i = 0; i < 64 && fd_ >= 0; i++) {
        struct iovec part = {buffer_.data(), buffer_.size()};
        alignas(struct cmsghdr) char control[CMSG_SPACE(4 * sizeof(int))];
        struct msghdr m = {};
        m.msg_iov = &part;
        m.msg_iovlen = 1;
        m.msg_control = control;
        m.msg_controllen = sizeof(control);
        ssize_t n = recvmsg(fd_, &m, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            return lost(strerror(errno));
        }
        if (n == 0) return lost("the window server closed the connection");
        int fd = -1;
        for (struct cmsghdr* c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
            if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
            size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t k = 0; k < count; k++) {
                int received;
                memcpy(&received, CMSG_DATA(c) + k * sizeof(int), sizeof(int));
                if (fd < 0) fd = received;
                else ::close(received);
            }
        }
        if (static_cast<size_t>(n) >= sizeof(luma_header) && !(m.msg_flags & MSG_TRUNC) && onMessage) {
            EventLoop::Scope scope;
            onMessage(reinterpret_cast<const luma_header*>(buffer_.data()), static_cast<size_t>(n), fd);
        }
        if (fd >= 0) ::close(fd);
    }
}

// --- Shared memory ------------------------------------------------------------------
bool SharedMemory::create(const char* name, size_t bytes)
{
    release();
    fd = minios_shm_create(name, bytes);
    if (fd < 0) return false;
    data = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        data = nullptr;
        closeFd();
        return false;
    }
    size = bytes;
    return true;
}
void SharedMemory::closeFd()
{
    if (fd >= 0) ::close(fd);
    fd = -1;
}
void SharedMemory::release()
{
    if (data) munmap(data, size);
    data = nullptr;
    size = 0;
    closeFd();
}

// --- Clipboard and drag data ------------------------------------------------------------
constexpr size_t maxData = 256u << 20;

bool packBundle(const DataBundle& bundle, luma_data* m, SharedMemory* memory)
{
    size_t total = 0, count = 0;
    for (const auto& item : bundle.items) {
        if (count == LUMA_MAX_FORMATS) break;
        if (item.first.empty() || item.first.size() >= sizeof(m->formats[0].mime)) continue;
        if (item.second.size() > maxData - total) return false;
        copyText(m->formats[count].mime, item.first);
        m->formats[count].offset = static_cast<uint32_t>(total);
        m->formats[count].size = static_cast<uint32_t>(item.second.size());
        total += item.second.size();
        count++;
    }
    m->count = static_cast<uint32_t>(count);
    if (!memory->create("data", std::max<size_t>(total, 1))) return false;
    count = 0;
    for (const auto& item : bundle.items) {
        if (count == m->count) break;
        if (item.first.empty() || item.first.size() >= sizeof(m->formats[0].mime)) continue;
        if (!item.second.empty())
            memcpy(static_cast<char*>(memory->data) + m->formats[count].offset, item.second.data(), item.second.size());
        count++;
    }
    return true;
}

DataBundle unpackBundle(const luma_data& m, int fd)
{
    DataBundle bundle;
    size_t count = std::min<size_t>(m.count, LUMA_MAX_FORMATS);
    struct stat st = {};
    size_t size = 0;
    const char* data = nullptr;
    if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size > 0 && static_cast<uint64_t>(st.st_size) <= maxData) {
        size = static_cast<size_t>(st.st_size);
        void* p = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) data = static_cast<const char*>(p);
    }
    for (size_t i = 0; i < count; i++) {
        const luma_format& f = m.formats[i];
        std::string mime = readText(f.mime), bytes;
        if (mime.empty() || bundle.has(mime.c_str())) continue;
        if (fd >= 0) {
            if (!data || f.offset > size || f.size > size - f.offset) continue;
            bytes.assign(data + f.offset, f.size);
        }
        bundle.items.emplace_back(std::move(mime), std::move(bytes));
    }
    if (data) munmap(const_cast<char*>(data), size);
    return bundle;
}

}  // namespace mk
