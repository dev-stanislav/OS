// The Linux display is private to this window. Decode off the UI thread and
// allow only one request in flight, including during window changes.
#include "desktop.h"
#include <minikit/minikit.h>
#include <pcbridge/link.h>
#include <base/files.h>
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
    const char* id;
    const char* title;
    int width, height, titleBar;
    bool steam() const { return service == Helper::Steam; }
    bool wine() const { return service == Helper::Wine; }
    bool persistent() const { return steam() || wine(); }
};

constexpr Display telegram{Helper::Desktop, "telegramvm", "Telegram Desktop", 960, 624, 24};
constexpr Display steam{Helper::Steam, "steamvm", "Steam", 1120, 680, 0};
constexpr Display wineDesktop{Helper::Wine, "winevm", "Wine", 1120, 680, 0};
constexpr size_t capacity = 128;
constexpr size_t pasteLimit = 1024;
enum Action : uint8_t { Motion, Press, Release, Wheel, Key, Text, Reset, Fit, KeyDown, KeyUp };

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

    bool open(HostLink& channel, Display display, const string& path)
    {
        Endpoint endpoint(display.service);
        if (!endpoint.port) {
            error = display.wine() ? "Run Setup Wine.cmd and restart MiniOS." :
                    display.steam() ? "Run Setup Steam.cmd and restart MiniOS." :
                                      "Run Setup Telegram.cmd and restart MiniOS.";
            return false;
        }

        // Read only a local file explicitly selected in MiniOS. Its name and
        // path are never interpreted as a host command or sent to the helper.
        uint8_t mode = 0;
        string data;
        if (!path.empty()) {
            auto ext = base::pathExtension(path);
            mode = ext == "exe" ? 1 : ext == "msi" ? 2 : 0;
            struct stat st{};
            error = "Choose a readable EXE or MSI up to 32 MiB.";
            if (!display.wine() || !mode || stat(path.c_str(), &st) || !S_ISREG(st.st_mode) ||
                st.st_size <= 0 || st.st_size > (32 << 20) || !base::readFile(path, &data, 32 << 20) ||
                data.size() != size_t(st.st_size)) return false;
        }

        error = "Could not start the Linux desktop.";
        if (!channel.open(endpoint)) return false;
        string message = endpoint.hello + char(mode);
        unsigned char result[5]{};
        auto limit = base::nowMs() + 97000;
        auto status = [&] {
            return channel.transfer(result, sizeof(result), false, limit) && !memcmp(result, message.data(), 4);
        };
        if (!channel.transfer(message.data(), message.size(), true, limit) || !status()) return false;
        if (result[4] == 1)
            error = display.wine() ? "Close the other Wine window first." :
                    display.steam() ? "Steam is already open or closing." : "Telegram Desktop is already open.";
        if (mode) {
            if (result[4] != 3) return false;
            error = "Could not load this EXE or MSI in Wine.";
            uint32_t length = uint32_t(data.size());
            if (!channel.transfer(&length, sizeof(length), true, limit) ||
                !channel.transfer(data.data(), length, true, limit)) return false;
            limit = base::nowMs() + 97000;
            if (!status()) return false;
        }
        return result[4] == 0;
    }

    void read(HostLink& channel, Display display, const string& path, bool first, vector<Input>& events)
    {
        if (first && !open(channel, display, path)) return;
        error = "The Linux desktop session ended.";
        uint32_t count = uint32_t(events.size()), length = 0;
        auto until = base::nowMs() + (display.persistent() ? 85000 : 18000);
        string packet(reinterpret_cast<const char*>(&count), sizeof(count));
        if (count) packet.append(reinterpret_cast<const char*>(events.data()), count * sizeof(Input));
        if (count > capacity || !channel.transfer(packet.data(), packet.size(), true, until) ||
            !channel.transfer(&length, sizeof(length), false, until)) return;
        if (display.persistent() && length == 0xffffffffu) {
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
                w < 96 || h < 64 || w > display.width || h > display.height ||
                (!display.persistent() && (w != display.width || h != display.height))) return;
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
    const string program;
    std::shared_ptr<HostLink> channel;
    std::shared_ptr<int> alive = std::make_shared<int>(0);
    vector<Input> events;
    Image image;
    string error;
    int timer = 0, idle = 0, usedMiB = -1;
    bool pending = false;
    unsigned inputEpoch = 0;
    void discardInput()
    {
        ++inputEpoch;
        events.clear();
    }

    bool full = false, fit = false, game = false, hadWindow = false;
    int top() const { return full ? 0 : display.titleBar; }
    void toggleTitle()
    {
        full = !full;
        invalidate();
    }
    Rect viewport() const
    {
        auto r = bounds();
        int width = image ? image.width() : display.width;
        int height = (image ? image.height() : display.height) - top();
        float scale = std::min(r.w / width, r.h / height);
        float w = width * scale, h = height * scale;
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
        // Keep the wire limit independent of the pending text. The Linux
        // renderer has 32 spare keycodes for non-Latin characters per burst.
        size_t count = 0, unicode = 0;
        while (count < events.size() && count < capacity) {
            const auto& e = events[count];
            if (e.kind == Text && e.value > 127 && ++unicode > 24) break;
            ++count;
        }
        vector<Input> batch;
        if (count == events.size()) batch.swap(events);
        else {
            batch.assign(events.begin(), events.begin() + count);
            events.erase(events.begin(), events.begin() + count);
        }
        auto reply = std::make_shared<Frame>();
        std::weak_ptr<int> guard = alive;
        pending = true;
        auto start = base::nowMs();
        runAsync(
            [reply, link = channel, first, spec = display, file = first ? program : string(),
             batch = std::move(batch)]() mutable {
                reply->read(*link, spec, file, first, batch);
            },
            [this, guard, reply, start] {
                if (guard.expired()) return;
                pending = false;
                if (!reply->error.empty()) {
                    error = tr(reply->error.c_str());
                    channel.reset();
                    fit = game = hadWindow = false;
                    discardInput();
                    image = {};
                    Application::get().updateMenus();
                    usedMiB = -1;
                    invalidate();
                    return;
                }
                if (reply->usedMiB >= 0) {
                    fit = game = false;
                    if (image || usedMiB != reply->usedMiB) {
                        if (image) Application::get().updateMenus();
                        image = {};
                        discardInput();
                        usedMiB = reply->usedMiB;
                        invalidate();
                    }
                    schedule(350);
                    return;
                }
                if (reply->image) {
                    hadWindow = true;
                    usedMiB = -1;
                    if (!image) Application::get().updateMenus();
                    image = std::move(reply->image);
                    invalidate();
                    idle = 0;
                } else if (idle < 32)
                    ++idle;
                int interval = focused() ? (idle > 10 ? 220 : idle > 4 ? 105 : 45) : 420;
                auto elapsed = base::nowMs() - start;
                schedule(!events.empty() || elapsed >= uint64_t(interval) ? 0 : interval - int(elapsed));
            });
    }

    void queue(Input event)
    {
        if (!image || !error.empty()) return;
        if (!events.empty() && event.kind == Motion && events.back().kind == Motion)
            events.back() = event;
        else if (events.size() < capacity + pasteLimit)
            events.push_back(event);
        else {
            discardInput();
            events.push_back({Reset});
        }
        schedule();
    }

    void pasteText()
    {
        if (!image || game || !focused()) return;
        std::weak_ptr<int> guard = alive;
        clipboard::getText([this, guard, epoch = ++inputEpoch](string text) {
            if (guard.expired() || epoch != inputEpoch || !focused() || !image || game || text.empty()) return;
            if (!base::utf8Valid(text) || text.find('\0') != string::npos) return;
            // Only explicit plain text goes to this client. Never synthesize
            // a submit, focus change or accelerator from clipboard contents.
            vector<Input> input;
            int offset = 0;
            uint32_t previous = 0;
            while (uint32_t c = gfx_utf8_next(text.data(), int(text.size()), &offset)) {
                if (c == '\n' && previous == '\r') {
                    previous = c;
                    continue;
                }
                previous = c;
                if (c == '\r' || c == '\n' || c == '\t' || c == 0x2028 || c == 0x2029) c = ' ';
                if (c < 32 || (c >= 127 && c < 160)) continue;
                if (input.size() >= pasteLimit) {
                    showError(window(), display.title, tr("Paste up to 1024 characters at a time."));
                    return;
                }
                input.push_back({Text, 1, 0, 0, 0, c});
            }
            if (input.empty()) return;
            // Old kits ignore Text.detail and keep typing each character.
            // Updated kits publish only complete pastes to the private X server.
            input.front().detail |= 2;
            input.back().detail |= 4;
            if (events.size() + input.size() > pasteLimit + capacity) {
                showError(window(), display.title, tr("Wait for the previous paste to finish."));
                return;
            }
            events.insert(events.end(), input.begin(), input.end());
            schedule();
        });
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

    void wineTool(uint32_t key)
    {
        if (!display.wine() || !channel || !error.empty() || events.size() >= capacity) return;
        events.push_back({Key, 255, 0, 0, 6, key});
        schedule();
    }

    void toggleFit()
    {
        if (!image) return;
        fit = !fit;
        queue({Fit, uint8_t(fit)});
        Application::get().updateMenus();
    }

    void toggleGame()
    {
        if (!image) return;
        discardInput();
        queue({Reset});
        game = !game;
        Application::get().updateMenus();
    }

    bool gameKey(const KeyEvent& e, Action action)
    {
        const int keys[] = {KEY_ENTER, KEY_BACKSPACE, KEY_DELETE, KEY_TAB, KEY_ESC, KEY_LEFT, KEY_RIGHT,
                            KEY_UP, KEY_DOWN, KEY_HOME, KEY_END, KEY_PAGEUP, KEY_PAGEDOWN, KEY_INSERT,
                            KEY_LEFTSHIFT, KEY_RIGHTSHIFT, KEY_LEFTCTRL, KEY_RIGHTCTRL, KEY_LEFTALT, KEY_RIGHTALT,
                            KEY_SPACE, KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9,
                            KEY_F10, KEY_F11, KEY_F12};
        for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
            if (e.code != keys[i] && !(i == 0 && e.code == KEY_KPENTER)) continue;
            queue({action, uint8_t(i)});
            return true;
        }
        if (e.base < 32 || e.base > 126) return false;
        queue({action, 255, 0, 0, 0, e.base});
        return true;
    }

    static int button(int b) { return b == 2 ? 3 : b == 3 ? 2 : 1; }

public:
    Desktop(Display spec, string file) : display(spec), program(std::move(file))
    {
        focusable = true;
        vector<MenuItem> items;
        if (display.titleBar)
            items.emplace_back(tr("Toggle Linux title bar"), [this] { toggleTitle(); }, "Ctrl+Shift+F");
        if (display.persistent()) {
            if (display.wine()) {
                items.push_back({tr("Drive C:"), [this] { wineTool('e'); }, "Ctrl+Alt+E"});
                items.push_back({tr("Drive D:"), [this] { wineTool('i'); }, "Ctrl+Alt+I"});
                items.push_back({tr("Uninstall programs…"), [this] { wineTool('p'); }, "Ctrl+Alt+P"});
                items.push_back({tr("Wine settings…"), [this] { wineTool('w'); }, "Ctrl+Alt+W"});
                items.push_back(MenuItem::line());
            }
            items.push_back(MenuItem(tr("Fit active window"), [this] { toggleFit(); }, "Ctrl+Shift+F")
                                .checkIf([this] { return fit; }).enableIf([this] { return bool(image); }));
            items.push_back(MenuItem(tr("Game controls"), [this] { toggleGame(); }, "Ctrl+Shift+G")
                                .checkIf([this] { return game; }).enableIf([this] { return bool(image); }));
        }
        auto paste = MenuItem(tr("Paste text from MiniOS"), [this] { pasteText(); }, "Ctrl+Shift+V");
        paste.enableIf([this] { return image && !game; });
        Application::get().setMenus({{tr("Edit"), vector<MenuItem>{paste}},
                                     {display.wine() ? "Wine" : tr("View"), std::move(items)}});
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
            p.fill(r, display.persistent() ? 0xff18222f : t.dark ? 0xff181c25 : 0xffebeff4);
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
        p.icon(Application::get().info().icon, {r.w / 2 - 32, mid - 83, 64, 64});
        string opening = display.wine() ? tr("Starting Wine…") :
                         display.steam() ? tr("Starting Steam…") : tr("Starting Telegram Desktop…");
        string hint = display.wine() ? tr("Open drive C: with Ctrl+Alt+E.") :
                      display.steam() ? tr("The first Steam update may take several minutes.") :
                                        tr("Linux · Private desktop");
        if (display.wine() && hadWindow) opening = tr("Wine is running");
        p.text(error.empty() ? opening : error,
               {16, mid - 6, r.w - 32, 30}, {18, Weight::SemiBold}, t.text, TextAlign::Center);
        p.text(error.empty() ? hint : tr("Press F5 to try again."),
               {16, mid + 27, r.w - 32, 26}, {14}, t.textSecondary, TextAlign::Center);
        if (usedMiB >= 0)
            p.text(string(tr(display.wine() ? "Used on the Wine disk" : "Used on the Steam disk")) +
                       " · " + std::to_string(usedMiB) + " MiB",
                   {16, mid + 56, r.w - 32, 24}, {13, Weight::Medium}, t.accentText, TextAlign::Center);
    }

    void focusChanged(bool active) override
    {
        if (!active) {
            discardInput();
            queue({Reset});
        }
        schedule();
    }

    bool mouseDown(const MouseEvent& e) override
    {
        if (!image || e.button < 1 || e.button > 3 || !viewport().contains(e.pos)) return false;
        ++inputEpoch;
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
    void keyUp(const KeyEvent& e) override
    {
        if (game && image && focused()) gameKey(e, KeyUp);
    }

    bool keyDown(const KeyEvent& e) override
    {
        if (!focused() || e.mods.super) return false;
        if (!error.empty() && e.is(KEY_F5)) {
            error.clear();
            invalidate();
            schedule();
            return true;
        }
        if (display.wine() && e.mods.ctrl && e.mods.alt && !e.mods.shift &&
            (e.code == KEY_E || e.code == KEY_I || e.code == KEY_P || e.code == KEY_W)) {
            if (!e.repeat) {
                if (game) queue({Reset});
                wineTool(e.code == KEY_E ? 'e' : e.code == KEY_I ? 'i' : e.code == KEY_P ? 'p' : 'w');
            }
            return true;
        }
        if (!image) return false;
        if (!game && e.mods.ctrl && e.mods.shift && !e.mods.alt && e.code == KEY_V) {
            if (!e.repeat) pasteText();
            return true;
        }
        if (display.titleBar && e.mods.ctrl && e.mods.shift && !e.mods.alt && e.code == KEY_F) {
            if (!e.repeat) toggleTitle();
            return true;
        }
        if (display.persistent() && e.mods.ctrl && e.mods.shift && !e.mods.alt) {
            if (e.code == KEY_F || e.code == KEY_G) {
                if (!e.repeat) {
                    if (e.code == KEY_F) toggleFit();
                    else toggleGame();
                }
                return true;
            }
        }
        if (game) return e.repeat || gameKey(e, KeyDown);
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
    const auto& spec = client == DesktopApp::Wine ? wineDesktop : client == DesktopApp::Steam ? steam : telegram;
    Application app(spec.id, argc, argv);
    base::loadTranslations(base::rootPath("/Applications/pcapps.miniapp/") + base::language() + ".lang");
    app.onLaunch = [&] {
        auto area = app.workArea();
        auto* host = Window::create({.title = spec.title,
                                     .size = {std::min(float(spec.width), area.w - 20),
                                              std::min(float(spec.height - spec.titleBar + 38), area.h - 12)},
                                     .minSize = {480, 338}});
        auto* view = host->setContent<Desktop>(spec, spec.wine() && argc == 3 ? argv[2] : "");
        host->show();
        host->setFocus(view);
        host->activate();
    };
    return app.run();
}
