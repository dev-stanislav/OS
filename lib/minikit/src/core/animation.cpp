// Animations advance once per drawn frame of their window, so an invisible
// window costs nothing.
#include "loop.h"

#include <cmath>
#include <cstring>

namespace mk {

namespace {

struct Animation {
    int id;
    ViewRef owner;
    std::string key;                    // "" = none
    uint64_t start;
    int ms;
    Easing easing;
    std::function<void(float)> step;
    std::function<void()> done;
};
std::vector<std::unique_ptr<Animation>>& running()
{
    static auto* list = new std::vector<std::unique_ptr<Animation>>;
    return *list;
}
int nextId = 1;
bool insideDone;

// Value of a CSS-style cubic Bezier timing curve at time x.
float bezier(float x1, float y1, float x2, float y2, float x)
{
    auto at = [](float a, float b, float t) {
        float u = 1 - t;
        return 3 * u * u * t * a + 3 * u * t * t * b + t * t * t;
    };
    float lo = 0, hi = 1;
    for (int i = 0; i < 14; i++) {
        float mid = (lo + hi) / 2;
        (at(x1, x2, mid) < x ? lo : hi) = mid;
    }
    return at(y1, y2, (lo + hi) / 2);
}

float ease(Easing e, float t)
{
    if (t <= 0) return 0;
    if (t >= 1) return 1;
    switch (e) {
    case Easing::Linear: return t;
    case Easing::EaseOut: return bezier(0.2f, 0.0f, 0.0f, 1.0f, t);
    case Easing::EaseInOut: return bezier(0.4f, 0.0f, 0.2f, 1.0f, t);
    case Easing::Spring: {
        // Slightly underdamped: one overshoot of about 5%, at rest at t = 1.
        float damping = std::exp(-6.5f * t);
        float value = 1 - damping * (std::cos(6.8f * t) + 0.95f * std::sin(6.8f * t));
        return value + (1 - value) * t * t * t * t;
    }
    }
    return t;
}

void removeById(int id)
{
    auto& list = running();
    for (size_t i = 0; i < list.size(); i++)
        if (list[i]->id == id) {
            // Its function may be on the stack.
            EventLoop::get().later([dead = std::shared_ptr<Animation>(std::move(list[i]))] {});
            list.erase(list.begin() + static_cast<ptrdiff_t>(i));
            return;
        }
}

}  // namespace

void stopAnimation(View* owner, const char* key)
{
    if (!key) return;
    for (const auto& a : running())
        if (a->owner.get() == owner && a->key == key) {
            removeById(a->id);
            return;
        }
}

void animate(View* owner, int ms, Easing easing, std::function<void(float)> step,
             std::function<void()> done, const char* key)
{
    if (!owner) return;
    stopAnimation(owner, key);
    EventLoop& loop = EventLoop::get();
    if (theme().reduceMotion || ms <= 0) {
        ViewRef alive(owner);
        if (step) step(1);
        if (!done || !alive) return;
        // An endless animation starts itself again from done(): keep its period.
        int delay = insideDone ? std::max(ms, 16) : 0;
        loop.startTimer(delay, false, [alive, done = std::move(done)] {
            if (!alive) return;
            insideDone = true;
            done();
            insideDone = false;
        });
        return;
    }
    auto a = std::make_unique<Animation>();
    a->id = nextId++;
    a->owner = owner;
    if (key) a->key = key;
    a->start = loop.now();
    a->ms = ms;
    a->easing = easing;
    a->step = std::move(step);
    a->done = std::move(done);
    running().push_back(std::move(a));
}

bool hasAnimations(Window* window)
{
    for (const auto& a : running())
        if (a->owner && a->owner->window() == window) return true;
    return false;
}

void tickAnimations(Window* window)
{
    EventLoop::Scope scope;
    uint64_t now = EventLoop::get().now();
    std::vector<int> ids;
    for (const auto& a : running())
        if (!a->owner || a->owner->window() == window) ids.push_back(a->id);
    for (int id : ids) {
        Animation* a = nullptr;
        for (const auto& candidate : running())
            if (candidate->id == id) a = candidate.get();
        if (!a) continue;
        if (!a->owner) {
            removeById(id);
            continue;
        }
        float t = std::min(1.0f, static_cast<float>(now - a->start) / static_cast<float>(a->ms));
        if (a->step) a->step(ease(a->easing, t));
        if (t < 1) continue;
        // step() may have stopped or replaced this animation.
        bool alive = false;
        for (const auto& candidate : running()) alive |= candidate->id == id;
        if (!alive) continue;
        std::function<void()> done = std::move(a->done);
        bool ownerAlive = static_cast<bool>(a->owner);
        removeById(id);
        if (done && ownerAlive) {
            insideDone = true;
            done();
            insideDone = false;
        }
    }
}

}  // namespace mk
