#include <base/files.h>
#include <base/prefs.h>
#include <base/strings.h>

#include <fcntl.h>
#include <minios.h>
#include <poll.h>
#include <signal.h>
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "internal.h"

namespace base {
namespace {

using detail::Fd;
using detail::Lock;

bool validName(std::string_view name, std::string_view extra)
{
    if (name.empty() || name.size() > 100 || name[0] == '.') return false;
    for (char c : name) {
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!plain && !std::strchr("._-", c) && extra.find(c) == std::string_view::npos) return false;
    }
    return true;
}

// One value per line: line breaks, backslashes and blanks at the ends are
// escaped.  Unknown escapes stay as they are, for files written by hand.
std::string encodeValue(std::string_view value)
{
    std::string out;
    for (size_t i = 0; i < value.size(); i++) {
        char c = value[i];
        bool end = i == 0 || i + 1 == value.size();
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t' && end) out += "\\t";
        else if (c == ' ' && end) out += "\\s";
        else if (c != '\0') out += c;
    }
    return out;
}
std::string decodeValue(std::string_view text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] != '\\' || i + 1 == text.size()) {
            out += text[i];
            continue;
        }
        char c = text[++i];
        switch (c) {
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 's': out += ' '; break;
        case '\\': out += '\\'; break;
        default: out += '\\', out += c;
        }
    }
    return out;
}

// Splits "key = value"; false for comments, empty and malformed lines.
bool parseLine(std::string_view line, std::string* key, std::string* value)
{
    std::string text = trim(line);
    size_t equals = text.find('=');
    if (text.empty() || text[0] == '#' || equals == std::string::npos) return false;
    *key = trim(std::string_view(text).substr(0, equals));
    *value = decodeValue(trim(std::string_view(text).substr(equals + 1)));
    return !key->empty();
}

constexpr size_t kMaxFile = 4u << 20;

void readInto(const std::string& path, std::map<std::string, std::string>* values)
{
    std::string text, key, value;
    if (path.empty() || !readFile(path, &text, kMaxFile)) return;
    for (const std::string& line : split(text, '\n'))
        if (parseLine(line, &key, &value)) (*values)[key] = value;
}

// Root writing into a home directory must not be led elsewhere by its owner.
bool trustedDirectory(const std::string& directory, const std::string& home)
{
    struct stat a, b;
    if (geteuid() != 0) return true;
    return lstat(directory.c_str(), &a) == 0 && S_ISDIR(a.st_mode) &&
           stat(home.c_str(), &b) == 0 && (a.st_uid == b.st_uid || a.st_uid == 0);
}

// ~/Library/Preferences, owned by whoever owns the home directory.
bool preparePreferences(const std::string& directory)
{
    std::string library = pathParent(directory), home = pathParent(library);
    for (const std::string& path : {library, directory}) {
        if (isDirectory(path)) continue;
        if (!isDirectory(pathParent(path)) && !makeDirs(pathParent(path))) return false;
        if (mkdir(path.c_str(), 0755) < 0) {
            if (errno == EEXIST && isDirectory(path)) continue;
            return false;
        }
        struct stat st;
        if (geteuid() == 0 && stat(pathParent(path).c_str(), &st) == 0 &&
            lchown(path.c_str(), st.st_uid, st.st_gid) < 0)
            return false;
    }
    if (trustedDirectory(directory, home)) return true;
    errno = EACCES;
    return false;
}

// --- Watching --------------------------------------------------------------------
// A Prefs object depends on two directories but offers one descriptor.  One
// thread per process watches the directories and passes on what concerns each
// object; that also spares programs from waking up for foreign domains.
struct Watcher {
    struct Directory {
        std::string path;
        int fd = -1;                    // -1: does not exist yet, tried again
        int users = 0;
    };
    struct Client {
        const void* owner;
        std::string file, directories[2];
        int pipe;                       // write end, non-blocking
    };
    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    std::vector<Directory> directories;
    std::vector<Client> clients;
    int wake[2] = {-1, -1};

    static void poke(int fd)
    {
        char byte = 1;
        ssize_t ignored = write(fd, &byte, 1);      // full: a wake-up is pending
        (void)ignored;
    }
    void notify(const std::string& directory, const std::string& name)
    {
        for (Client& c : clients)
            if ((c.directories[0] == directory || c.directories[1] == directory) &&
                (name.empty() || name == c.file))
                poke(c.pipe);
    }
    void openDirectory(Directory* d)
    {
        d->fd = minios_fs_watch(d->path.c_str(), FSW_CREATE | FSW_DELETE | FSW_MODIFY | FSW_RENAME);
        if (d->fd >= 0) fcntl(d->fd, F_SETFD, FD_CLOEXEC);
    }

    void run()
    {
        std::vector<struct pollfd> polls;
        std::vector<struct fs_event> events(16);
        for (;;) {
            polls.assign(1, {wake[0], POLLIN, 0});
            bool missing = false;
            {
                Lock lock(&mutex);
                for (Directory& d : directories) {
                    if (d.fd < 0) {
                        openDirectory(&d);
                        // It appeared: what it holds is news for everybody.
                        if (d.fd >= 0) notify(d.path, "");
                    }
                    if (d.fd >= 0) polls.push_back({d.fd, POLLIN, 0});
                    else missing = true;
                }
            }
            int n = poll(polls.data(), static_cast<nfds_t>(polls.size()), missing ? 1000 : -1);
            if (n <= 0) continue;
            if (polls[0].revents) {
                char bytes[64];
                ssize_t ignored = read(wake[0], bytes, sizeof(bytes));
                (void)ignored;
            }
            for (size_t i = 1; i < polls.size(); i++) {
                if (!polls[i].revents) continue;
                // Only this thread closes watches, so the descriptor is still ours.
                ssize_t got = read(polls[i].fd, events.data(), events.size() * sizeof(events[0]));
                if (got < 0 && errno == EINTR) continue;
                size_t count = got > 0 ? static_cast<size_t>(got) / sizeof(events[0]) : 0;
                Lock lock(&mutex);
                for (Directory& d : directories) {
                    if (d.fd != polls[i].fd) continue;
                    bool lost = !count;
                    for (size_t k = 0; k < count; k++) {
                        struct fs_event& e = events[k];
                        std::string name(e.name, strnlen(e.name, sizeof(e.name)));
                        if (e.mask & FSW_OVERFLOW) name.clear();
                        notify(d.path, name);
                        lost = lost || (name.empty() && e.mask & (FSW_DELETE | FSW_RENAME));
                    }
                    if (lost) {                 // the directory itself is gone
                        close(d.fd);
                        d.fd = -1;
                        notify(d.path, "");
                    }
                }
            }
            Lock lock(&mutex);
            for (size_t i = directories.size(); i-- > 0;) {
                if (directories[i].users) continue;
                if (directories[i].fd >= 0) close(directories[i].fd);
                directories.erase(directories.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
    }
    static void* threadMain(void* self)
    {
        pthread_setname_np(pthread_self(), "prefs-watch");
        static_cast<Watcher*>(self)->run();
        return nullptr;
    }

    bool start()                        // with the mutex held
    {
        if (wake[0] >= 0) return true;
        if (pipe2(wake, O_CLOEXEC | O_NONBLOCK) < 0) return false;
        pthread_t thread;
        // Signals are the business of the program's own threads.
        sigset_t all, old;
        sigfillset(&all);
        pthread_sigmask(SIG_SETMASK, &all, &old);
        int error = pthread_create(&thread, nullptr, threadMain, this);
        pthread_sigmask(SIG_SETMASK, &old, nullptr);
        if (!error) return pthread_detach(thread), true;
        close(wake[0]);
        close(wake[1]);
        wake[0] = wake[1] = -1;
        errno = error;
        return false;
    }

    int add(const void* owner, const std::string& user, const std::string& system)
    {
        Lock lock(&mutex);
        int ends[2];
        if (!start() || pipe2(ends, O_CLOEXEC | O_NONBLOCK) < 0) return -1;
        Client c = {owner, pathName(user), {pathParent(user), pathParent(system)}, ends[1]};
        for (int i = 0; i < (c.directories[0] == c.directories[1] ? 1 : 2); i++) {
            auto same = [&](const Directory& d) { return d.path == c.directories[i]; };
            auto it = std::find_if(directories.begin(), directories.end(), same);
            if (it == directories.end()) {
                Directory d;
                d.path = c.directories[i];
                openDirectory(&d);      // now: later changes must not be missed
                it = directories.insert(directories.end(), d);
            }
            it->users++;
        }
        clients.push_back(c);
        poke(wake[1]);
        return ends[0];
    }
    void removeClient(const void* owner)
    {
        Lock lock(&mutex);
        for (size_t i = 0; i < clients.size(); i++) {
            Client& c = clients[i];
            if (c.owner != owner) continue;
            for (Directory& d : directories)
                if (d.path == c.directories[0] || d.path == c.directories[1]) d.users--;
            close(c.pipe);
            clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(i));
            poke(wake[1]);
            return;
        }
    }
};
// Never destroyed: the thread uses it until the process ends.
Watcher& watcher()
{
    static Watcher* w = new Watcher;
    return *w;
}
[[maybe_unused]] Watcher& createdBeforeMain = watcher();

}  // namespace

// --- Prefs --------------------------------------------------------------------------

Prefs::Prefs(std::string domain) : Prefs(std::move(domain), homeDir()) {}

Prefs::Prefs(std::string domain, std::string home) : domain_(std::move(domain))
{
    if (!validName(domain_, "")) return;
    std::string file = "/Library/Preferences/" + domain_ + ".conf";
    userPath_ = home == "/" ? file : home + file;
    systemPath_ = rootPath(file);
    values_ = load();
}

Prefs::~Prefs()
{
    if (watch_ < 0) return;
    watcher().removeClient(this);
    close(watch_);
}

std::map<std::string, std::string> Prefs::load() const
{
    std::map<std::string, std::string> values;
    readInto(systemPath_, &values);
    if (userPath_ != systemPath_) readInto(userPath_, &values);
    return values;
}

bool Prefs::has(const char* key) const { return values_.find(key) != values_.end(); }
std::string Prefs::get(const char* key, const char* def) const
{
    auto it = values_.find(key);
    return it == values_.end() ? std::string(def) : it->second;
}
int Prefs::getInt(const char* key, int def) const
{
    double value;                       // "3.0" was meant as a number, too
    if (!parseDouble(get(key), &value) || value < -2147483648.0 || value > 2147483647.0) return def;
    return static_cast<int>(value);
}
double Prefs::getDouble(const char* key, double def) const
{
    double value;
    return parseDouble(get(key), &value) ? value : def;
}
bool Prefs::getBool(const char* key, bool def) const
{
    std::string v = lower(get(key));
    if (v == "true" || v == "yes" || v == "on" || v == "1") return true;
    if (v == "false" || v == "no" || v == "off" || v == "0") return false;
    return def;
}
std::vector<std::string> Prefs::getList(const char* key) const { return parseList(get(key)); }

std::vector<std::string> Prefs::parseList(const std::string& text)
{
    // Blanks around the commas do not count, unless escaped.
    std::vector<std::string> out;
    std::string item;
    size_t keep = 0;                    // length up to the last significant character
    for (size_t i = 0; i <= text.size(); i++) {
        if (i == text.size() || text[i] == ',') {
            item.resize(keep);
            if (!item.empty()) out.push_back(item);
            item.clear();
            keep = 0;
        } else if (text[i] == '\\' && i + 1 < text.size()) {
            item += text[++i];
            keep = item.size();
        } else if (text[i] != ' ' || !item.empty()) {
            item += text[i];
            if (text[i] != ' ') keep = item.size();
        }
    }
    return out;
}
std::string Prefs::formatList(const std::vector<std::string>& values)
{
    std::string out;
    for (const std::string& value : values) {
        if (value.empty()) continue;
        if (!out.empty()) out += ',';
        for (size_t i = 0; i < value.size(); i++) {
            bool end = i == 0 || i + 1 == value.size();
            if (value[i] == ',' || value[i] == '\\' || (value[i] == ' ' && end)) out += '\\';
            out += value[i];
        }
    }
    return out;
}

// The only writer: replaces, adds and removes "key = value" lines.  The rest of
// the file, including comments and the order of lines, stays as it is.
class Editor {
public:
    explicit Editor(const std::string& text) : lines_(split(text, '\n'))
    {
        if (!lines_.empty() && lines_.back().empty()) lines_.pop_back();
    }
    bool get(const std::string& key, std::string* value) const
    {
        size_t at = find(key, value);
        return at < lines_.size();
    }
    void set(const std::string& key, const std::string& value)
    {
        std::string old;
        size_t at = find(key, &old);
        if (at < lines_.size() && old == value) return;
        changed_ = true;
        std::string line = key + " = " + encodeValue(value);
        if (at < lines_.size()) lines_[at] = line;
        else lines_.push_back(line);
    }
    void remove(const std::string& key)
    {
        std::string old;
        for (size_t at; (at = find(key, &old)) < lines_.size(); changed_ = true)
            lines_.erase(lines_.begin() + static_cast<std::ptrdiff_t>(at));
    }
    bool changed() const { return changed_; }
    std::string text() const { return lines_.empty() ? "" : join(lines_, "\n") + "\n"; }

private:
    // The last line with the key counts, as when reading.
    size_t find(const std::string& key, std::string* value) const
    {
        std::string k, v;
        for (size_t i = lines_.size(); i-- > 0;)
            if (parseLine(lines_[i], &k, &v) && k == key) return *value = v, i;
        return lines_.size();
    }
    std::vector<std::string> lines_;
    bool changed_ = false;
};

static bool editFile(const std::string& path, const std::function<void(Editor&)>& edit)
{
    std::string directory = pathParent(path), text;
    if (!preparePreferences(directory)) return false;
    detail::FileLock lock(directory + "/.lock", 0600);
    if (!lock.held()) return false;
    struct stat st;
    if (geteuid() == 0 && stat(directory.c_str(), &st) == 0 &&
        lchown((directory + "/.lock").c_str(), st.st_uid, st.st_gid) < 0)
        return false;
    if (!readFile(path, &text, kMaxFile) && errno != ENOENT) return false;
    Editor editor(text);
    edit(editor);
    if (!editor.changed()) return true;
    detail::ReplaceOptions options;
    options.followLink = geteuid() != 0;
    options.inheritOwner = true;
    return detail::replaceFile(path, editor.text(), options);
}

bool Prefs::update(const char* key, const std::function<bool(std::string* value)>& change)
{
    if (userPath_.empty() || !validName(key, "/+")) {
        errno = EINVAL;
        return false;
    }
    bool ok = editFile(userPath_, [&](Editor& editor) {
        std::string value;
        std::map<std::string, std::string> system;
        if (!editor.get(key, &value) && userPath_ != systemPath_) {
            readInto(systemPath_, &system);
            value = system[key];
        }
        if (change(&value)) editor.set(key, value);
    });
    int error = errno;
    values_ = load();                   // also what others changed in the meantime
    errno = error;
    return ok;
}

bool Prefs::apply(const std::map<std::string, std::string>& changed, const std::vector<std::string>& removed)
{
    bool valid = !userPath_.empty();
    for (const auto& [key, value] : changed) valid = valid && validName(key, "/+");
    for (const std::string& key : removed) valid = valid && validName(key, "/+");
    if (!valid) {
        errno = EINVAL;
        return false;
    }
    if (changed.empty() && !exists(userPath_)) return true;
    bool ok = editFile(userPath_, [&](Editor& editor) {
        for (const std::string& key : removed) editor.remove(key);
        for (const auto& [key, value] : changed) editor.set(key, value);
    });
    int error = errno;
    values_ = load();
    errno = error;
    return ok;
}

bool Prefs::set(const char* key, const std::string& value)
{
    return update(key, [&](std::string* v) { return *v = value, true; });
}
bool Prefs::set(const char* key, int value) { return set(key, format("%d", value)); }
bool Prefs::set(const char* key, double value) { return set(key, detail::numberText(value)); }
bool Prefs::set(const char* key, bool value) { return set(key, value ? "true" : "false"); }
bool Prefs::setList(const char* key, const std::vector<std::string>& values)
{
    return set(key, formatList(values));
}

bool Prefs::remove(const char* key) { return apply({}, {key}); }

int Prefs::watchFd()
{
    if (watch_ < 0 && !userPath_.empty()) {
        // A read-only home is fine: then there is nothing to watch in it.
        if (userPath_ != systemPath_) preparePreferences(pathParent(userPath_));
        watch_ = watcher().add(this, userPath_, systemPath_);
        // Changes between the constructor and now would go unnoticed.
        if (watch_ >= 0 && load() != values_) {
            Lock lock(&watcher().mutex);
            for (Watcher::Client& c : watcher().clients)
                if (c.owner == this) Watcher::poke(c.pipe);
        }
    }
    return watch_;
}

bool Prefs::reload()
{
    char bytes[64];
    if (watch_ >= 0)
        while (read(watch_, bytes, sizeof(bytes)) > 0) {}
    std::map<std::string, std::string> values = userPath_.empty() ? values_ : load();
    if (values == values_) return false;
    values_ = std::move(values);
    return true;
}

}  // namespace base
