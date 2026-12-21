// Volumes, the state of the sound service, interface sounds.
#include <audio/audio.h>
#include <base/files.h>
#include <base/prefs.h>
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

#include "client.h"

namespace audio {

struct Control::Impl {
    Connection connection, watcher;
};

Control::Control() : p_(std::make_unique<Impl>()) {}
Control::~Control() = default;

Status Control::status()
{
    struct Answer {
        luma_audio_reply reply;
        luma_audio_info info;
        luma_audio_app apps[LUMA_AUDIO_MAX_APPS];
    };
    Status out;
    auto a = std::make_unique<Answer>();
    long n = -1;
    // The second attempt is for a service that was started again.
    for (int tries = 0; tries < 2 && n < 0; tries++) {
        if (p_->connection.fd() < 0 && !p_->connection.open(nullptr)) return out;
        n = p_->connection.send(LUMA_AUDIO_INFO)
            ? p_->connection.answer(LUMA_AUDIO_INFO, a.get(), sizeof(*a)) : -1;
        if (n < 0) p_->connection.close();
    }
    if (n < long(offsetof(Answer, apps)) || a->info.app_size != sizeof(luma_audio_app)) return out;
    const luma_audio_info& i = a->info;
    auto text = [](const char (&f)[LUMA_AUDIO_NAME]) { return std::string(f, strnlen(f, sizeof(f))); };
    out.service = true;
    out.device = i.device == LUMA_AUDIO_READY;
    out.busy = i.device == LUMA_AUDIO_BUSY;
    out.deviceName = text(i.name);
    out.active = i.open;
    out.rate = int(i.rate);
    out.volume = int(i.volume), out.muted = i.muted;
    out.latencyMs = int(i.delay_us / 1000);
    out.settingsUid = int(i.settings_uid);
    for (int k = 0; k < 2; k++) out.peak[k] = float(i.peak[k]) / 65536.0f;
    size_t there = (size_t(n) - offsetof(Answer, apps)) / sizeof(luma_audio_app);
    for (size_t k = 0; k < std::min<size_t>(i.apps, there); k++) {
        const luma_audio_app& from = a->apps[k];
        AppVolume v;
        v.app = text(from.app), v.title = text(from.title);
        v.uid = int(from.uid), v.pid = int(from.pid);
        v.volume = int(from.volume), v.muted = from.muted;
        v.streams = int(from.streams), v.playing = from.playing;
        for (int c = 0; c < 2; c++) v.peak[c] = float(from.peak[c]) / 65536.0f;
        out.apps.push_back(std::move(v));
    }
    return out;
}

bool Control::setAppVolume(const std::string& app, int percent, bool muted, int uid)
{
    luma_audio_request r = {};
    r.op = LUMA_AUDIO_APP_VOLUME;
    r.value[0] = uint32_t(std::clamp(percent, 0, 100)), r.value[1] = muted;
    r.value[2] = uid < 0 ? uint32_t(getuid()) : uint32_t(uid);
    setText(r.app, app);
    for (int tries = 0; tries < 2; tries++) {
        if (p_->connection.fd() < 0 && !p_->connection.open(nullptr)) return false;
        luma_audio_reply reply;
        long n = p_->connection.send(r) ? p_->connection.answer(r.op, &reply, sizeof(reply)) : -1;
        if (n >= 0) return !reply.status;
        p_->connection.close();
    }
    return false;
}

int Control::watchFd()
{
    if (p_->watcher.fd() >= 0) return p_->watcher.fd();
    luma_audio_reply reply;
    if (p_->watcher.open(nullptr) && p_->watcher.send(LUMA_AUDIO_WATCH, 1) &&
        p_->watcher.answer(LUMA_AUDIO_WATCH, &reply, sizeof(reply)) > 0)
        return p_->watcher.fd();
    p_->watcher.close();
    return -1;
}

bool Control::acknowledge()
{
    bool changed = p_->watcher.changed;
    p_->watcher.changed = false;
    while (p_->watcher.fd() >= 0) {
        int e = p_->watcher.event();
        if (e == LUMA_AUDIO_CHANGED) changed = true;
        if (e < 0) p_->watcher.close(), changed = true;     // ask watchFd() again
        if (e <= 0) break;
    }
    return changed;
}

Status status() { return Control().status(); }

// ---------------------------------------------------------------------------
int masterVolume() { return std::clamp(base::Prefs("sound").getInt("volume", 70), 0, 100); }
bool masterMuted() { return base::Prefs("sound").getBool("muted", false); }

bool setMasterVolume(int percent, bool store)
{
    static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    percent = std::clamp(percent, 0, 100);
    if (store) return base::Prefs("sound").set("volume", percent);
    pthread_mutex_lock(&mutex);
    // Under the lock: MiniOS builds without thread-safe local statics.
    static Connection connection;
    bool done = false;
    for (int tries = 0; tries < 2 && !done; tries++) {
        if (connection.fd() < 0 && !connection.open(nullptr)) break;
        luma_audio_reply reply = {};
        long n = connection.send(LUMA_AUDIO_MASTER, uint32_t(percent), 0)
            ? connection.answer(LUMA_AUDIO_MASTER, &reply, sizeof(reply)) : -1;
        if (n < 0) connection.close();
        done = n >= 0 && !reply.status;
        if (n >= 0) break;
    }
    pthread_mutex_unlock(&mutex);
    return done;
}

bool setMasterMuted(bool muted) { return base::Prefs("sound").set("muted", muted); }

// ---------------------------------------------------------------------------
static bool playFile(const std::string& path, const std::string& name)
{
    auto d = Decoder::open(path);
    if (!d) return false;
    Output out;
    Output::Options o;
    o.rate = d->info().rate, o.channels = d->info().channels;
    o.int16 = d->info().bits == 16;
    double length = d->info().duration();
    o.bufferMs = length > 0 && length < 5 ? int(length * 1000) + 1 : 5000;
    o.title = name;
    if (!out.open(o)) return false;
    std::vector<int16_t> buffer(4096 * size_t(o.channels));
    while (size_t n = d->read(buffer.data(), 4096))
        if (out.write(buffer.data(), n, 10000) < n) return false;
    out.detach();               // the service finishes it alone
    return true;
}

bool playSound(const std::string& name, bool wait)
{
    static int running = 0;
    if (name.empty() || name.size() > 64) return false;
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    if (!base::Prefs("sound").getBool("effects", true)) return false;
    std::string path = base::rootPath("/System/Library/Sounds/" + name + ".wav");
    if (!base::exists(path)) return false;
    if (wait) return playFile(path, name);
    // Not many at once, whatever happens in the program.
    if (__atomic_add_fetch(&running, 1, __ATOMIC_ACQ_REL) > 8) {
        __atomic_sub_fetch(&running, 1, __ATOMIC_ACQ_REL);
        return false;
    }
    auto job = std::make_unique<std::pair<std::string, std::string>>(path, name);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 << 10);
    pthread_t thread;
    bool ok = !pthread_create(&thread, &attr, [](void* arg) -> void* {
        std::unique_ptr<std::pair<std::string, std::string>> j(
            static_cast<std::pair<std::string, std::string>*>(arg));
        playFile(j->first, j->second);
        __atomic_sub_fetch(&running, 1, __ATOMIC_ACQ_REL);
        return nullptr;
    }, job.get());
    pthread_attr_destroy(&attr);
    if (ok) job.release();
    else __atomic_sub_fetch(&running, 1, __ATOMIC_ACQ_REL);
    return ok;
}

}  // namespace audio
