// The event loop: descriptors, timers, posted functions, deferred destruction.
// Private to MiniKit.
#pragma once

#include <minikit/view.h>

#include <poll.h>

namespace mk {

// A pointer to a view that becomes null when the view is destroyed.
class ViewRef {
public:
    ViewRef(View* v = nullptr);
    ViewRef(const ViewRef& o) : ViewRef(o.view_) {}
    ViewRef& operator=(const ViewRef& o) { view_ = o.view_; return *this; }
    ViewRef& operator=(View* v) { view_ = v; return *this; }
    ~ViewRef();
    View* get() const { return view_; }
    View* operator->() const { return view_; }
    explicit operator bool() const { return view_ != nullptr; }
    static void viewDestroyed(View* v);
private:
    View* view_;
    ViewRef *prev_, *next_;
};

class EventLoop {
public:
    static EventLoop& get();

    uint64_t now() const;                       // ms, monotonic
    void useManualClock();                      // tests: time only moves by advance()
    void advanceClock(uint64_t ms) { manual_ += ms; }

    int startTimer(int ms, bool repeat, std::function<void()> fn);
    void stopTimer(int id);
    void post(std::function<void()> fn);        // from any thread
    void runAsync(std::function<void()> work, std::function<void()> done);
    int watch(int fd, bool read, bool write, std::function<void()> fn);
    void setWatch(int id, bool read, bool write);
    void unwatch(int id);

    // Destroys the view when no event is being delivered any more.
    void dispose(std::unique_ptr<View> view);
    void later(std::function<void()> fn);       // at the end of the current event

    // Everything that calls application code opens a scope; deferred work runs
    // when the outermost one ends.
    class Scope {
    public:
        Scope() { get().depth_++; }
        ~Scope() { get().leave(); }
    };

    // Called before every wait: lays out and draws.  Returns the longest time to
    // wait in ms, -1 = forever.
    std::function<int()> beforeWait;

    int run();                                  // returns the exit code
    void quit(int code = 0);
    bool quitting() const { return quit_; }
    void iterate(int maxWaitMs);                // one round, for tests
    bool runDueWork();                          // timers and posted functions only
    int timeToNextTimer() const;                // ms, -1 = none

private:
    EventLoop();
    void leave();
    bool runPosted();
    bool runTimers();

    struct Timer {
        int id;
        uint64_t due;
        int interval;                           // 0 = once
        std::function<void()> fn;
    };
    struct Watch {
        int id, fd;
        short events;
        std::function<void()> fn;
    };
    std::vector<Timer> timers_;
    std::vector<Watch> watches_;
    std::vector<std::unique_ptr<View>> graveyard_;
    std::vector<std::function<void()>> later_;
    int nextId_ = 1, depth_ = 0, exitCode_ = 0;
    bool quit_ = false, manualClock_ = false;
    uint64_t manual_ = 1000;
};

// --- Animations --------------------------------------------------------------------
// Advances the animations of views in this window (null: of views without one).
void tickAnimations(Window* window);
bool hasAnimations(Window* window);

}  // namespace mk
