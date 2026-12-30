// The Linux display is private to this window. Decode off the UI thread and
// allow only one request in flight, including during window changes.
#include "desktop.h"
#include <minikit/minikit.h>
#include <pcbridge/link.h>
#include <algorithm>
#include <cstring>

namespace
{
using namespace mk;
using namespace pcbridge;
using std::string;
using std::vector;

// The pinned Telegram build draws a 24 px title bar at 96 dpi. Luma supplies
// window controls. Leave the complete guest display accessible via View.
struct Display {
    Helper service;
    const char* title;
    int width, height, titleBar;
    bool steam() const { return service == Helper::Steam; }
};

constexpr Display telegram{Helper::Desktop, "Telegram Desktop", 960, 624, 24};
constexpr Display steam{Helper::Steam, "Steam", 1120, 680, 0};
constexpr size_t capacity = 128;
enum Action : uint8_t { Motion, Press, Release, Wheel, Key, Text, Reset };

struct Input {
    Action kind;
    uint8_t detail = 0;
    uint16_t x = 0, y = 0, mods = 0;
    uint32_t value = 0;
};
static_assert(sizeof(Input) == 12);

struct Frame {
    Image image;
    string error;
    int usedMiB = -1;

    void read(HostLink& channel, Display display, bool first, vector<Input>& events)
    {
        if (first) {
            Endpoint endpoint(display.service);
            if (!endpoint.port) {
                error = display.steam() ? "Run Setup Steam.cmd and restart MiniOS." :
                                         "Run Setup Telegram.cmd and restart MiniOS.";
                return;
            }
            error = "Could not start the Linux desktop.";
            if (!channel.open(endpoint)) return;
            string message = endpoint.hello + char(0);
            unsigned char result[5]{};
            auto limit = base::nowMs() + 97000;
            if (!channel.transfer(message.data(), message.size(), true, limit) ||
                !channel.transfer(result, sizeof(result), false, limit) || memcmp(result, message.data(), 4)) return;
            if (result[4] == 1)
                error = display.steam() ? "Steam is already open or closing." : "Telegram Desktop is already open.";
            if (result[4]) return;
        }
        error = "The Linux desktop session ended.";
        uint32_t count = uint32_t(events.size()), length = 0;
        auto until = base::nowMs() + 18000;
        string packet(reinterpret_cast<const char*>(&count), sizeof(count));
        if (count) packet.append(reinterpret_cast<const char*>(events.data()), count * sizeof(Input));
        if (count > capacity || !channel.transfer(packet.data(), packet.size(), true, until) ||
            !channel.transfer(&length, sizeof(length), false, until)) return;
        if (display.steam() && length == 0xffffffffu) {
            uint32_t used = 0;
            if (!channel.transfer(&used, sizeof(used), false, until) || used > 32768) return;
            usedMiB = int(used);
        } else if (length) {
            if (length > 2 * 1024 * 1024) return;
            string jpeg(length, '\0');
            if (!channel.transfer(jpeg.data(), length, false, until)) return;
            int w = 0, h = 0;
            const char* format = nullptr;
            error = "Could not display this frame.";
            if (length < 2 || uint8_t(jpeg[0]) != 255 || uint8_t(jpeg[1]) != 216 ||
                !gfx_image_info(jpeg.data(), length, &w, &h, &format) ||
                w != display.width || h != display.height) return;
            image = Image::decode(jpeg.data(), length);
            if (!image) return;
        } else if (first)
            return;
        error.clear();
    }
};

class Desktop final : public View
{
    const Display display;
    std::shared_ptr<HostLink> channel;
    std::shared_ptr<int> alive = std::make_shared<int>(0);
    vector<Input> events;
    Image image;
    string error;
    int timer = 0, idle = 0, usedMiB = -1;
    bool pending = false;
    bool full = false;
    int top() const { return full ? 0 : display.titleBar; }
    void toggleTitle()
    {
        full = !full;
        invalidate();
    }
    Rect viewport() const
    {
        auto r = bounds();
        float scale = std::min(r.w / display.width, r.h / (display.height - top()));
        float w = display.width * scale, h = (display.height - top()) * scale;
        return {(r.w - w) / 2, (r.h - h) / 2, w, h};
    }

    void schedule(int delay = 0)
    {
        if (pending || !error.empty()) return;
        if (timer) stopTimer(timer);
        timer = startTimer(delay, false, [this] {
            timer = 0;
            request();
        });
    }

    void request()
    {
        if (image && events.empty() && window() && !window()->isVisible()) {
            schedule(500);
            return;
        }
        bool first = !channel;
        if (first) channel = std::make_shared<HostLink>();
        auto reply = std::make_shared<Frame>();
        std::weak_ptr<int> guard = alive;
        pending = true;
        auto start = base::nowMs();
        runAsync(
            [reply, link = channel, first, spec = display, batch = std::move(events)]() mutable {
                reply->read(*link, spec, first, batch);
            },
            [this, guard, reply, start] {
                if (guard.expired()) return;
                pending = false;
                if (!reply->error.empty()) {
                    error = tr(reply->error.c_str());
                    channel.reset();
                    events.clear();
                    image = {};
                    usedMiB = -1;
                    invalidate();
                    return;
                }
                if (reply->usedMiB >= 0) {
                    if (image || usedMiB != reply->usedMiB) {
                        image = {};
                        events.clear();
                        usedMiB = reply->usedMiB;
                        invalidate();
                    }
                    schedule(350);
                    return;
                }
                if (reply->image) {
                    usedMiB = -1;
                    image = std::move(reply->image);
                    invalidate();
                    idle = 0;
                } else if (idle < 32)
                    ++idle;
                int interval = focused() ? (idle > 10 ? 220 : idle > 4 ? 105 : 45) : 420;
                auto elapsed = base::nowMs() - start;
                schedule(!events.empty() || elapsed >= uint64_t(interval) ? 0 : interval - int(elapsed));
            });
        events.clear();
    }

    void queue(Input event)
    {
        if (!image || !error.empty()) return;
        if (!events.empty() && event.kind == Motion && events.back().kind == Motion)
            events.back() = event;
        else if (events.size() < capacity)
            events.push_back(event);
        else {
            events.clear();
            events.push_back({Reset});
        }
        schedule();
    }

    void pointer(Action action, Point p, int detail = 0)
    {
        auto r = viewport();
        if (r.empty()) return;
        int width = display.width, height = display.height;
        uint16_t x = uint16_t(std::clamp(int((p.x - r.x) * width / r.w), 0, width - 1));
        uint16_t y = uint16_t(std::clamp(top() + int((p.y - r.y) * (height - top()) / r.h), top(), height - 1));
        queue({action, uint8_t(detail), x, y});
    }

    static int button(int b) { return b == 2 ? 3 : b == 3 ? 2 : 1; }

public:
    Desktop(Window* host, Display spec) : display(spec)
    {
        focusable = true;
        if (display.titleBar)
            Application::get().setMenus({{tr("View"), vector<MenuItem>{
                {tr("Toggle Linux title bar"), [this] { toggleTitle(); }, "Ctrl+Shift+F"}}}});
        host->addShortcut("F5", [this] {
            if (error.empty()) return;
            error.clear();
            invalidate();
            schedule();
        });
        schedule();
    }

    ~Desktop() override
    {
        alive.reset();
        if (timer) stopTimer(timer);
    }

    void paint(Painter& p) override
    {
        auto r = bounds();
        const auto& t = theme();
        if (image) {
            p.fill(r, t.dark ? 0xff181c25 : 0xffebeff4);
            auto view = viewport();
            float offset = top() * view.w / display.width;
            p.save();
            p.clip(view);
            p.image(image, {view.x, view.y - offset, view.w, view.h + offset});
            p.restore();
            return;
        }
        p.fill(r, t.window);
        float mid = r.h / 2;
        p.icon("apps/pcapps", {r.w / 2 - 32, mid - 83, 64, 64});
        string opening = display.steam() ? tr("Starting Steam…") : tr("Starting Telegram Desktop…");
        string hint = display.steam() ? tr("The first Steam update may take several minutes.") :
                                        tr("Linux · Temporary profile");
        p.text(error.empty() ? opening : error,
               {16, mid - 6, r.w - 32, 30}, {18, Weight::SemiBold}, t.text, TextAlign::Center);
        p.text(error.empty() ? hint : tr("Press F5 to try again."),
               {16, mid + 27, r.w - 32, 26}, {14}, t.textSecondary, TextAlign::Center);
        if (usedMiB >= 0)
            p.text(string(tr("Used on the Steam disk")) + " · " + std::to_string(usedMiB) + " MiB",
                   {16, mid + 56, r.w - 32, 24}, {13, Weight::Medium}, t.accentText, TextAlign::Center);
    }

    void focusChanged(bool active) override
    {
        if (!active) {
            events.clear();
            queue({Reset});
        }
        schedule();
    }

    bool mouseDown(const MouseEvent& e) override
    {
        if (!image || e.button < 1 || e.button > 3 || !viewport().contains(e.pos)) return false;
        focus();
        pointer(Press, e.pos, button(e.button));
        return true;
    }
    void mouseUp(const MouseEvent& e) override { pointer(Release, e.pos, button(e.button)); }
    void mouseDrag(const MouseEvent& e) override { pointer(Motion, e.pos); }
    void mouseMove(const MouseEvent& e) override
    {
        if (focused() && viewport().contains(e.pos)) pointer(Motion, e.pos);
    }
    bool scroll(const ScrollEvent& e) override
    {
        if (!focused() || !viewport().contains(e.pos) || !e.dy) return false;
        pointer(Wheel, e.pos, e.dy < 0 ? 4 : 5);
        return true;
    }
    bool keyDown(const KeyEvent& e) override
    {
        if (!image || !focused() || e.mods.super) return false;
        if (display.titleBar && e.mods.ctrl && e.mods.shift && !e.mods.alt && e.code == KEY_F) {
            if (!e.repeat) toggleTitle();
            return true;
        }
        uint16_t mods = uint16_t(e.mods.shift | (e.mods.ctrl << 1) | (e.mods.alt << 2));
        const int keys[] = {KEY_ENTER, KEY_BACKSPACE, KEY_DELETE, KEY_TAB, KEY_ESC, KEY_LEFT, KEY_RIGHT,
                            KEY_UP, KEY_DOWN, KEY_HOME, KEY_END, KEY_PAGEUP, KEY_PAGEDOWN, KEY_INSERT};
        for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
            if (keys[i] != e.code && !(i == 0 && e.code == KEY_KPENTER)) continue;
            queue({Key, uint8_t(i), 0, 0, mods});
            return true;
        }
        if (e.mods.ctrl || e.mods.alt) {
            if (e.base < 32 || e.base > 126) return false;
            queue({Key, 255, 0, 0, mods, e.base});
            return true;
        }
        if (e.text.empty() || !base::utf8Valid(e.text)) return false;
        int offset = 0;
        while (uint32_t c = gfx_utf8_next(e.text.data(), int(e.text.size()), &offset))
            if (c >= 32 && (c < 127 || c >= 160)) queue({Text, 0, 0, 0, 0, c});
        return true;
    }
};
}

int linuxDesktop(int argc, char** argv, DesktopApp client)
{
    Application app("pcapps", argc, argv);
    app.onLaunch = [&] {
        const auto& spec = client == DesktopApp::Steam ? steam : telegram;
        auto area = app.workArea();
        auto* host = Window::create({.title = spec.title,
                                     .size = {std::min(float(spec.width), area.w - 20),
                                              std::min(float(spec.height - spec.titleBar + 38), area.h - 12)},
                                     .minSize = {480, 338}});
        auto* view = host->setContent<Desktop>(host, spec);
        host->show();
        host->setFocus(view);
        host->activate();
    };
    return app.run();
}
