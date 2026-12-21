#include <audio/audio.h>
#include <pthread.h>

#include <algorithm>
#include <cmath>

#include "client.h"

namespace audio {

// `mutex` protects everything but the decoder and `chunk`, which only the thread
// uses.  Commands change fields and interrupt a waiting write(); the thread
// then looks at what is wanted.
struct Player::Impl : std::enable_shared_from_this<Player::Impl> {
    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
    pthread_t thread = {};
    bool running = false, quit = false;
    Player* owner = nullptr;            // nullptr: destroyed, nothing is called
    Post post;

    State state = Empty;
    bool wantPlay = false;
    bool loadPending = false;
    double seekTo = -1;                 // seconds, < 0 = none
    std::string path, error;
    Info info;
    Tags tags;
    int volume = 100;
    int64_t base = 0;                   // file position when the output was at 0

    Output output;
    std::unique_ptr<Decoder> decoder;

    struct Lock {
        explicit Lock(Impl& p) : p_(p) { pthread_mutex_lock(&p_.mutex); }
        ~Lock() { pthread_mutex_unlock(&p_.mutex); }
        Impl& p_;
    };

    void notify(bool ended)
    {
        auto call = [weak = weak_from_this(), ended] {
            auto self = weak.lock();
            Player* player = nullptr;
            if (self) {
                Lock lock(*self);
                player = self->owner;
            }
            if (!player) return;
            if (ended && player->onEnd) player->onEnd();
            else if (!ended && player->onChange) player->onChange();
        };
        if (post) post(call);
        else call();
    }
    // With the lock held.
    void wake()
    {
        output.interrupt();
        pthread_cond_signal(&cond);
    }
    double position()
    {
        if (seekTo >= 0) return seekTo;
        if (state == Empty || state == Loading || state == Failed || !info.rate) return 0;
        int64_t frame = base + output.position();
        if (info.frames >= 0) frame = std::min(frame, info.frames);
        return double(frame) / info.rate;
    }

    void run()
    {
        pthread_setname_np(pthread_self(), "player");
        std::vector<float> chunk;
        size_t used = 0, filled = 0;    // frames of the chunk
        bool atEnd = false;
        pthread_mutex_lock(&mutex);
        while (!quit) {
            if (loadPending) {
                loadPending = false;
                std::string file = path;
                pthread_mutex_unlock(&mutex);
                output.close();
                decoder.reset();
                std::string reason;
                auto next = file.empty() ? nullptr : Decoder::open(file, &reason);
                Output::Options o;
                bool ok = false;
                if (next) {
                    o.rate = next->info().rate, o.channels = next->info().channels;
                    o.bufferMs = 250;
                    o.title = !next->tags().title.empty() ? next->tags().title
                                                          : file.substr(file.rfind('/') + 1);
                    pthread_mutex_lock(&mutex);
                    o.volume = volume;
                    pthread_mutex_unlock(&mutex);
                    ok = output.open(o, &reason);
                }
                pthread_mutex_lock(&mutex);
                used = filled = 0, atEnd = false;
                if (loadPending || quit) continue;          // another file meanwhile
                if (file.empty()) continue;
                output.setVolume(volume);
                if (ok) {
                    decoder = std::move(next);
                    info = decoder->info(), tags = decoder->tags();
                    base = 0;
                    state = wantPlay ? Playing : Paused;
                } else {
                    error = reason;
                    state = Failed;
                }
                pthread_mutex_unlock(&mutex);
                notify(false);
                pthread_mutex_lock(&mutex);
                continue;
            }
            if (decoder && seekTo >= 0) {
                double wanted = seekTo, target = std::min(wanted * info.rate, 9e15);
                pthread_mutex_unlock(&mutex);
                output.flush();
                // A file that cannot be positioned goes on where it was.
                decoder->seek(int64_t(target + 0.5));
                pthread_mutex_lock(&mutex);
                base = decoder->position();
                used = filled = 0, atEnd = false;
                if (seekTo == wanted) seekTo = -1;          // else: once more
                continue;
            }
            if (state != Playing) {
                pthread_cond_wait(&cond, &mutex);
                continue;
            }
            size_t channels = size_t(info.channels);
            pthread_mutex_unlock(&mutex);
            if (used == filled && !atEnd) {
                chunk.resize(2048 * channels);
                used = 0;
                filled = decoder->read(chunk.data(), 2048);
                atEnd = filled < 2048;
            }
            bool ended = false;
            if (used < filled) used += output.write(&chunk[used * channels], filled - used, 1000);
            else ended = output.drain(1000);
            pthread_mutex_lock(&mutex);
            if (ended && state == Playing && seekTo < 0 && !loadPending) {
                state = Ended;
                pthread_mutex_unlock(&mutex);
                notify(false);
                notify(true);
                pthread_mutex_lock(&mutex);
            }
        }
        pthread_mutex_unlock(&mutex);
        output.close();
        decoder.reset();
    }
};

Player::Player(Post post) : p_(std::make_shared<Impl>())
{
    p_->owner = this;
    p_->post = std::move(post);
}

Player::~Player()
{
    {
        Impl::Lock lock(*p_);
        p_->owner = nullptr;
        p_->quit = true;
        p_->wake();
    }
    if (p_->running) pthread_join(p_->thread, nullptr);
}

void Player::load(const std::string& path, bool playNow)
{
    Impl& p = *p_;
    {
        Impl::Lock lock(p);
        p.path = path;
        p.error.clear();
        p.info = Info(), p.tags = Tags();
        p.wantPlay = playNow;
        p.seekTo = -1, p.base = 0;
        p.loadPending = true;
        p.state = path.empty() ? Empty : Loading;
        if (!p.running && !path.empty()) {
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setstacksize(&attr, 512 << 10);
            p.running = !pthread_create(&p.thread, &attr, [](void* self) -> void* {
                static_cast<Impl*>(self)->run();
                return nullptr;
            }, &p);
            pthread_attr_destroy(&attr);
            if (!p.running) p.state = Failed, p.error = "Out of memory";
        }
        p.wake();
    }
    p.notify(false);
}

void Player::play()
{
    Impl& p = *p_;
    bool changed = false;
    {
        Impl::Lock lock(p);
        p.wantPlay = true;
        if (p.state == Ended) p.seekTo = p.seekTo < 0 ? 0 : p.seekTo;
        if (p.state == Paused || p.state == Ended) {
            p.state = Playing;
            p.output.play();
            p.wake();
            changed = true;
        }
    }
    if (changed) p.notify(false);
}

void Player::pause()
{
    Impl& p = *p_;
    bool changed = false;
    {
        Impl::Lock lock(p);
        p.wantPlay = false;
        if (p.state == Playing) {
            p.state = Paused;
            p.output.pause();
            p.wake();
            changed = true;
        }
    }
    if (changed) p.notify(false);
}

void Player::toggle()
{
    State s = state();
    bool playing = s == Playing;
    if (s == Loading) {
        Impl::Lock lock(*p_);
        playing = p_->wantPlay;
    }
    playing ? pause() : play();
}

void Player::stop() { load("", false); }

void Player::seek(double seconds)
{
    Impl& p = *p_;
    bool changed = false;
    {
        Impl::Lock lock(p);
        if (p.state == Empty || p.state == Failed || !(seconds == seconds)) return;
        if (p.info.duration() >= 0) seconds = std::min(seconds, p.info.duration());
        p.seekTo = std::max(seconds, 0.0);
        if (p.state == Ended) p.state = Paused, p.output.pause(), changed = true;
        p.wake();
    }
    if (changed) p.notify(false);
}

Player::State Player::state() const { Impl::Lock lock(*p_); return p_->state; }
std::string Player::error() const { Impl::Lock lock(*p_); return p_->error; }
std::string Player::path() const { Impl::Lock lock(*p_); return p_->path; }
double Player::position() const { Impl::Lock lock(*p_); return p_->position(); }
double Player::duration() const { Impl::Lock lock(*p_); return p_->info.duration(); }
Info Player::info() const { Impl::Lock lock(*p_); return p_->info; }
Tags Player::tags() const { Impl::Lock lock(*p_); return p_->tags; }
int Player::volume() const { Impl::Lock lock(*p_); return p_->volume; }

void Player::setVolume(int percent)
{
    Impl::Lock lock(*p_);
    p_->volume = std::clamp(percent, 0, 100);
    p_->output.setVolume(p_->volume);
}

}  // namespace audio
