#include "loop.h"

#include <base/system.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#include <minikit/window.h>

namespace mk {

// --- ViewRef ---------------------------------------------------------------------
static ViewRef* firstRef;

ViewRef::ViewRef(View* v) : view_(v), prev_(nullptr), next_(firstRef)
{
    if (firstRef) firstRef->prev_ = this;
    firstRef = this;
}
ViewRef::~ViewRef()
{
    if (prev_) prev_->next_ = next_;
    else firstRef = next_;
    if (next_) next_->prev_ = prev_;
}
void ViewRef::viewDestroyed(View* v)
{
    for (ViewRef* r = firstRef; r; r = r->next_)
        if (r->view_ == v) r->view_ = nullptr;
}

// --- State shared with other threads ------------------------------------------------
namespace {

struct Job {
    std::function<void()> work, done;
};
constexpr int maxWorkers = 16;
constexpr int maxIdleWorkers = 2;
pthread_mutex_t sharedLock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t workAvailable = PTHREAD_COND_INITIALIZER;
int wakePipe[2] = {-1, -1};

struct Shared {
    std::vector<std::function<void()>> posted;
    std::vector<Job> jobs;
    size_t head = 0;
    int workers = 0, idle = 0;

    Job takeJob()
    {
        Job result = std::move(jobs[head++]);
        if (head == jobs.size()) {
            jobs.clear();
            head = 0;
        } else if (head >= 64 && head >= jobs.size() / 2) {
            // Amortize compaction instead of shifting the queue on each pop.
            jobs.erase(jobs.begin(), jobs.begin() + static_cast<ptrdiff_t>(head));
            head = 0;
        }
        return result;
    }
};
Shared& shared()
{
    static Shared* s = new Shared;      // never destroyed: threads may outlive main()
    return *s;
}

struct Locked {
    Locked() { pthread_mutex_lock(&sharedLock); }
    ~Locked() { pthread_mutex_unlock(&sharedLock); }
};

void* workerMain(void* background)
{
    for (;;) {
        Job job;
        {
            Locked lock;
            Shared& s = shared();
            // Keep a small number of workers through short gaps between
            // thumbnails or frames. The UI-thread fallback must never wait.
            if (background && s.jobs.empty() && s.idle < maxIdleWorkers) {
                struct timespec until{};
                if (clock_gettime(CLOCK_REALTIME, &until) == 0) {
                    until.tv_nsec += 500000000;
                    if (until.tv_nsec >= 1000000000) {
                        until.tv_nsec -= 1000000000;
                        ++until.tv_sec;
                    }
                    ++s.idle;
                    while (s.jobs.empty())
                        if (pthread_cond_timedwait(&workAvailable, &sharedLock, &until) != 0) break;
                    --s.idle;
                }
            }
            if (s.jobs.empty()) {
                s.workers--;
                return nullptr;
            }
            job = s.takeJob();
        }
        job.work();
        job.work = nullptr;             // captured data goes before done() runs
        if (job.done) EventLoop::get().post(std::move(job.done));
    }
}

}  // namespace

EventLoop& EventLoop::get()
{
    static EventLoop* loop = new EventLoop;
    return *loop;
}

EventLoop::EventLoop()
{
    shared();
    if (pipe2(wakePipe, O_CLOEXEC | O_NONBLOCK) < 0) {
        base::logError("cannot create the wake-up pipe: %d", errno);
        wakePipe[0] = wakePipe[1] = -1;
    }
}

uint64_t EventLoop::now() const { return manualClock_ ? manual_ : base::nowMs(); }
void EventLoop::useManualClock() { manualClock_ = true; }

// --- Timers ----------------------------------------------------------------------------
int EventLoop::startTimer(int ms, bool repeat, std::function<void()> fn)
{
    ms = std::max(ms, repeat ? 1 : 0);
    int id = nextId_++;
    timers_.push_back({id, now() + static_cast<uint64_t>(ms), repeat ? ms : 0, std::move(fn)});
    return id;
}

void EventLoop::stopTimer(int id)
{
    for (size_t i = 0; i < timers_.size(); i++)
        if (timers_[i].id == id) {
            // The function may be the one that is running: free it afterwards.
            later([fn = std::move(timers_[i].fn)] {});
            timers_.erase(timers_.begin() + static_cast<ptrdiff_t>(i));
            return;
        }
}

int EventLoop::timeToNextTimer() const
{
    uint64_t t = now();
    int wait = -1;
    for (const Timer& timer : timers_) {
        uint64_t left = timer.due > t ? timer.due - t : 0;
        int ms = left > 60000 ? 60000 : static_cast<int>(left);
        if (wait < 0 || ms < wait) wait = ms;
    }
    return wait;
}

bool EventLoop::runTimers()
{
    bool any = false;
    uint64_t t = now();
    int newest = nextId_;               // timers started by callbacks wait a round
    for (;;) {
        Timer* due = nullptr;
        for (Timer& timer : timers_)
            if (timer.id < newest && timer.due <= t &&
                (!due || timer.due < due->due || (timer.due == due->due && timer.id < due->id)))
                due = &timer;
        if (!due) return any;
        any = true;
        Scope scope;
        if (due->interval) {
            // Skip what was missed instead of calling several times.
            due->due = t + static_cast<uint64_t>(due->interval);
            std::function<void()> fn = due->fn;
            fn();
        } else {
            std::function<void()> fn = std::move(due->fn);
            timers_.erase(timers_.begin() + (due - timers_.data()));
            fn();
        }
    }
}

// --- Posted functions and worker threads ---------------------------------------------------
void EventLoop::post(std::function<void()> fn)
{
    {
        Locked lock;
        auto& queue = shared().posted;
        queue.push_back(std::move(fn));
        // runPosted swaps out the entire queue under the same lock.
        if (queue.size() != 1) return;
    }
    char c = 0;
    if (wakePipe[1] >= 0)
        while (write(wakePipe[1], &c, 1) < 0 && errno == EINTR) {}
}

bool EventLoop::runPosted()
{
    std::vector<std::function<void()>> functions;
    {
        Locked lock;
        functions.swap(shared().posted);
    }
    for (auto& fn : functions) {
        Scope scope;
        fn();
        fn = nullptr;
    }
    return !functions.empty();
}

void EventLoop::runAsync(std::function<void()> work, std::function<void()> done)
{
    bool start = false;
    {
        Locked lock;
        Shared& s = shared();
        s.jobs.push_back({std::move(work), std::move(done)});
        if (s.idle) pthread_cond_signal(&workAvailable);
        if (s.workers < maxWorkers && s.jobs.size() - s.head > (size_t)s.idle) {
            ++s.workers;
            start = true;
        }
    }
    if (!start) return;
    pthread_t thread;
    if (pthread_create(&thread, nullptr, workerMain, &shared()) == 0) {
        pthread_detach(thread);
    } else {
        // Without threads the work is still done, only not in the background.
        post([] { workerMain(nullptr); });
    }
}

// --- Descriptors -------------------------------------------------------------------------------
static short pollEvents(bool read, bool write)
{
    return static_cast<short>((read ? POLLIN : 0) | (write ? POLLOUT : 0));
}
int EventLoop::watch(int fd, bool read, bool write, std::function<void()> fn)
{
    int id = nextId_++;
    watches_.push_back({id, fd, pollEvents(read, write), std::move(fn)});
    return id;
}
void EventLoop::setWatch(int id, bool read, bool write)
{
    for (Watch& w : watches_)
        if (w.id == id) w.events = pollEvents(read, write);
}
void EventLoop::unwatch(int id)
{
    for (size_t i = 0; i < watches_.size(); i++)
        if (watches_[i].id == id) {
            later([fn = std::move(watches_[i].fn)] {});
            watches_.erase(watches_.begin() + static_cast<ptrdiff_t>(i));
            return;
        }
}

// --- Deferred work ------------------------------------------------------------------------------
void EventLoop::dispose(std::unique_ptr<View> view)
{
    if (view) graveyard_.push_back(std::move(view));
}
void EventLoop::later(std::function<void()> fn) { later_.push_back(std::move(fn)); }

void EventLoop::leave()
{
    if (depth_ > 1) {
        depth_--;
        return;
    }
    // Still at depth 1, so work queued by destructors is picked up by the loop.
    while (!later_.empty() || !graveyard_.empty()) {
        auto functions = std::move(later_);
        later_.clear();
        for (auto& fn : functions) fn();
        functions.clear();
        auto views = std::move(graveyard_);
        graveyard_.clear();
    }
    depth_--;
}

// --- Running ----------------------------------------------------------------------------------------
bool EventLoop::runDueWork()
{
    bool posted = runPosted();
    return runTimers() || posted;
}

void EventLoop::iterate(int maxWaitMs)
{
    { Scope flush; }
    int wait = beforeWait ? beforeWait() : -1;
    int timer = timeToNextTimer();
    if (timer >= 0 && (wait < 0 || timer < wait)) wait = timer;
    if (maxWaitMs >= 0 && (wait < 0 || maxWaitMs < wait)) wait = maxWaitMs;
    if (quit_) return;

    std::vector<struct pollfd> fds;
    std::vector<int> ids;
    fds.push_back({wakePipe[0], POLLIN, 0});
    for (const Watch& w : watches_) {
        fds.push_back({w.fd, w.events, 0});
        ids.push_back(w.id);
    }
    int n = poll(fds.data(), static_cast<nfds_t>(fds.size()), wait);
    if (n > 0) {
        if (fds[0].revents & POLLIN) {
            char drain[256];
            while (read(wakePipe[0], drain, sizeof(drain)) == sizeof(drain)) {}
        }
        for (size_t i = 0; i < ids.size() && !quit_; i++) {
            if (!fds[i + 1].revents) continue;
            for (size_t k = 0; k < watches_.size(); k++) {      // may have been removed
                if (watches_[k].id != ids[i]) continue;
                if (fds[i + 1].revents & POLLNVAL) {
                    unwatch(ids[i]);                            // closed behind our back
                    break;
                }
                Scope scope;
                std::function<void()> fn = watches_[k].fn;
                fn();
                break;
            }
        }
    }
    if (!quit_) runDueWork();
}

int EventLoop::run()
{
    while (!quit_) iterate(-1);
    { Scope flush; }
    return exitCode_;
}

void EventLoop::quit(int code)
{
    quit_ = true;
    exitCode_ = code;
}

// --- Public functions ---------------------------------------------------------------------------------
int startTimer(int ms, bool repeat, std::function<void()> fn)
{
    return EventLoop::get().startTimer(ms, repeat, std::move(fn));
}
void stopTimer(int id) { EventLoop::get().stopTimer(id); }
void post(std::function<void()> fn) { EventLoop::get().post(std::move(fn)); }
void runAsync(std::function<void()> work, std::function<void()> done)
{
    EventLoop::get().runAsync(std::move(work), std::move(done));
}
int watchFd(int fd, bool read, bool write, std::function<void()> fn)
{
    return EventLoop::get().watch(fd, read, write, std::move(fn));
}
void unwatchFd(int id) { EventLoop::get().unwatch(id); }

}  // namespace mk
