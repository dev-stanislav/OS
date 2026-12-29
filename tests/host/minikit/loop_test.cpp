#include <pthread.h>

#include "core/loop.h"
#include "kit.h"

TEST(timers)
{
    ui::begin();
    std::string log;
    startTimer(30, false, [&] { log += "c"; });
    startTimer(10, false, [&] { log += "a"; });
    startTimer(20, false, [&] { log += "b"; });
    int id = startTimer(10, true, [&] { log += "."; });
    ui::advance(35);
    EQUAL(log, std::string("a..b.c") == log ? log : std::string("a.b..c") == log ? log : std::string("a.b.c."));
    stopTimer(id);
    log.clear();
    ui::advance(50);
    EQUAL(log, std::string(""));
    // Stopping timers inside timers.
    int second = 0;
    startTimer(5, false, [&] { stopTimer(second); });
    second = startTimer(5, false, [&] { log += "no"; });
    int repeating = 0, count = 0;
    repeating = startTimer(5, true, [&] { if (++count == 2) stopTimer(repeating); });
    ui::advance(100);
    EQUAL(log, std::string(""));
    EQUAL(count, 2);
}

TEST(posted_functions_keep_their_order)
{
    ui::begin();
    std::vector<int> order;
    for (int i = 0; i < 5; i++) post([&order, i] { order.push_back(i); });
    post([&] { post([&] { order.push_back(100); }); order.push_back(50); });
    CHECK(order.empty());
    ui::advance(0);
    CHECK((order == std::vector<int>{0, 1, 2, 3, 4, 50, 100}));
}

static std::vector<int>* arrived;
TEST(posting_from_threads)
{
    ui::begin();
    std::vector<int> got;
    arrived = &got;
    pthread_t threads[4];
    for (pthread_t& t : threads)
        pthread_create(&t, nullptr, [](void*) -> void* {
            for (int i = 0; i < 200; i++) post([i] { arrived->push_back(i); });
            return nullptr;
        }, nullptr);
    double limit = milliseconds() + 5000;
    while (got.size() < 800 && milliseconds() < limit) EventLoop::get().iterate(10);
    for (pthread_t t : threads) pthread_join(t, nullptr);
    EQUAL(got.size(), 800u);
}

TEST(run_async)
{
    ui::begin();
    int done = 0, sum = 0;
    pthread_t self = pthread_self();
    bool otherThread = true, mainThread = true;
    static int results[50];
    for (int i = 0; i < 50; i++)
        runAsync([i, self, &otherThread] {
            results[i] = i * 2;
            if (pthread_equal(self, pthread_self())) otherThread = false;
        }, [i, self, &done, &sum, &mainThread] {
            sum += results[i];
            done++;
            if (!pthread_equal(self, pthread_self())) mainThread = false;
        });
    double limit = milliseconds() + 5000;
    while (done < 50 && milliseconds() < limit) EventLoop::get().iterate(10);
    EQUAL(done, 50);
    EQUAL(sum, 49 * 50);
    CHECK(otherThread);
    CHECK(mainThread);
}

TEST(worker_bursts_preserve_every_completion)
{
    ui::begin();
    constexpr int count = 193;
    struct Results {
        int finished = 0;
        int work[count] = {};
        int completions[count] = {};
    };
    for (int burst = 0; burst < 3; ++burst) {
        auto result = std::make_shared<Results>();
        for (int i = 0; i < count; ++i)
            runAsync([i, result] { result->work[i] = 1 + i; }, [i, result] {
                ++result->completions[i];
                ++result->finished;
            });
        double limit = milliseconds() + 5000;
        while (result->finished < count && milliseconds() < limit) EventLoop::get().iterate(10);
        EQUAL(result->finished, count);
        if (result->finished != count) return;
        for (int i = 0; i < count; ++i) {
            EQUAL(result->completions[i], 1);
            EQUAL(result->work[i], i + 1);
        }
    }
}

TEST(animations)
{
    ui::begin();
    auto* w = window({100, 100});
    auto* v = w->setContent<Probe>();
    w->show();
    std::vector<float> steps;
    int done = 0;
    animate(v, 100, Easing::Linear, [&](float t) { steps.push_back(t); }, [&] { done++; }, "x");
    ui::advance(50);
    CHECK(!steps.empty() && steps.back() > 0.3f && steps.back() < 0.7f);
    // The same key replaces it: its done() is never called.
    animate(v, 100, Easing::EaseOut, [&](float t) { steps.push_back(t); }, [&] { done += 10; }, "x");
    ui::advance(300);
    EQUAL(steps.back(), 1.0f);
    EQUAL(done, 10);
    // It dies with its view.
    int late = 0;
    animate(v, 100, Easing::Linear, [&](float) { late++; }, [&] { late += 100; });
    int before = late;
    w->setContent<Probe>();
    ui::advance(300);
    CHECK(late - before <= 1);
    // Reduced motion: at once.
    ui::begin({.reduceMotion = true});
    w = window({100, 100});
    v = w->setContent<Probe>();
    w->show();
    float last = 0;
    done = 0;
    animate(v, 1000, Easing::EaseOut, [&](float t) { last = t; }, [&] { done++; });
    EQUAL(last, 1.0f);
    ui::advance(1000);
    EQUAL(done, 1);
}

TEST(clipboard_local)
{
    ui::begin();
    int changes = 0;
    clipboard::onChange = [&] { changes++; };
    clipboard::setText("copied");
    EQUAL(changes, 1);
    CHECK(clipboard::has("text/plain"));
    CHECK(!clipboard::has("image/png"));
    std::string got;
    clipboard::getText([&](std::string s) { got = s; });
    EQUAL(got, std::string("copied"));
    clipboard::get("image/png", [&](std::string s) { got = s; });
    EQUAL(got, std::string(""));
    clipboard::onChange = nullptr;
    DataBundle files = DataBundle::files({"/a b/c%.txt", "/d"});
    CHECK((files.filePaths() == std::vector<std::string>{"/a b/c%.txt", "/d"}));
    DataBundle bad;
    bad.set("text/uri-list", "http://x/y\r\nfile://host/x\r\nfile:///ok\r\n#c\r\nfile:///a%00b\r\nfile://");
    CHECK((bad.filePaths() == std::vector<std::string>{"/ok"}));
}

TEST(file_watch_and_descriptors)
{
    ui::begin();
    int fds[2];
    CHECK(pipe(fds) == 0);
    std::string got;
    int id = watchFd(fds[0], true, false, [&] {
        char c;
        if (read(fds[0], &c, 1) == 1) got += c;
    });
    CHECK(write(fds[1], "ab", 2) == 2);
    for (int i = 0; i < 10 && got.size() < 2; i++) EventLoop::get().iterate(10);
    EQUAL(got, std::string("ab"));
    unwatchFd(id);
    CHECK(write(fds[1], "c", 1) == 1);
    EventLoop::get().iterate(5);
    EQUAL(got, std::string("ab"));
    close(fds[0]);
    close(fds[1]);
}
