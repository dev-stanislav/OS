// The Windows WebView2 companion handles the public YouTube site only.
// Ripple owns the tabs, navigation history, input focus and presentation.
#include "youtube.h"
#include "../../lib/web/src/url.h"

namespace ripple
{
using std::string;
using base::Json;

string youtubeUrl(const string& url)
{
    if (url.size() > 4096 || url.find('\\') != string::npos) return {};
    for (char c : url)
        if (static_cast<unsigned char>(c) < 32 || c == 127) return {};
    auto site = web::parseUrl(url);
    if (!site.valid || !site.hasAuthority || !site.userinfo.empty() ||
        (site.scheme != "https" && site.scheme != "http") ||
        (!site.port.empty() && site.port != (site.scheme == "http" ? "80" : "443")))
        return {};
    const auto& h = site.host;
    if (h != "youtube.com" && h != "www.youtube.com" && h != "m.youtube.com" &&
        h != "youtu.be" && h != "consent.youtube.com")
        return {};
    site.scheme = "https";
    site.port.clear();
    if (site.path.empty()) site.path = "/";
    return site.str();
}

namespace
{
constexpr size_t maxImage = 2 * 1024 * 1024;
struct Response {
    Json data;
    mk::Image image;
    string error;

    void read(HostLink& link, const string& request, bool first)
    {
        error = "Немає зв’язку з RippleView. Перевірте запуск MiniOS і натисніть F5.";
        if (request.empty() || request.size() > 32768) return;
        string packet;
        if (first) {
            Endpoint host(Helper::Video);
            if (!link.open(host)) return;
            packet = host.hello;
        }
        uint32_t length = uint32_t(request.size());
        packet.append(reinterpret_cast<const char*>(&length), sizeof(length));
        packet += request;
        auto until = base::nowMs() + (first ? 38000 : 12000);
        uint32_t reply[2] = {};
        if (!link.transfer(packet.data(), packet.size(), true, until) ||
            !link.transfer(reply, sizeof(reply), false, until))
            return;
        if (!reply[0] || reply[0] > 16384 || reply[1] > maxImage) return;
        string meta(reply[0], '\0');
        if (!link.transfer(meta.data(), meta.size(), false, until) || !Json::parse(meta, &data) ||
            !data.isObject())
            return;
        if (data.has("error")) {
            error = data["error"].asString() == "runtime"
                        ? "Не вдалося відкрити WebView2 у Windows. Перевірте, чи встановлено WebView2 Runtime."
                        : "Не вдалося завантажити YouTube. Перевірте мережу та натисніть F5.";
            return;
        }
        const auto& source = data["url"].asString();
        if ((!source.empty() && youtubeUrl(source).empty()) || (reply[1] && source.empty())) return;
        if (reply[1]) {
            string jpeg(reply[1], '\0');
            if (!link.transfer(jpeg.data(), jpeg.size(), false, until)) return;
            int w = 0, h = 0;
            const char* format = nullptr;
            error = "Ripple не вдалося декодувати кадр YouTube. Натисніть F5.";
            if (jpeg.size() < 2 || uint8_t(jpeg[0]) != 255 || uint8_t(jpeg[1]) != 216 ||
                !gfx_image_info(jpeg.data(), jpeg.size(), &w, &h, &format) ||
                w < 1 || h < 1 || w > 1440 || h > 960)
                return;
            image = mk::Image::decode(jpeg.data(), jpeg.size());
            if (!image) return;
        }
        error.clear();
    }
};
}

YouTubeView::YouTubeView(string initial) : url(std::move(initial)), title("YouTube")
{
    if (!Endpoint(Helper::Video).port)
        error = "Для YouTube потрібен RippleView. Запустіть оновлений Start MiniOS.cmd у Windows.";
}

YouTubeView::~YouTubeView()
{
    alive.reset();
    if (timer) mk::stopTimer(timer);
}

void YouTubeView::sync(mk::Rect rect, float zoom, bool visible)
{
    area = rect;
    int w = std::clamp(int(rect.w + .5f), 240, 1440);
    int h = std::clamp(int(rect.h + .5f), 120, 960);
    int z = std::clamp(int(zoom * 100 + .5f), 60, 200);
    visible = visible && !area.empty();
    if (active == visible && width == w && height == h && percent == z) return;
    active = visible;
    width = w;
    height = h;
    percent = z;
    resized = true;
    if (!active) {
        sound = false;
        input.clear();
    }
    schedule();
}

void YouTubeView::toggleSound()
{
    if (silent || !active || !image || !error.empty()) return;
    sound = !sound;
    schedule();
}

void YouTubeView::queue(Json event)
{
    if (!active || !image || !error.empty()) return;
    if (!input.empty() && input.back()["kind"].asString() == "move" && event["kind"].asString() == "move")
        input.back() = std::move(event);
    else if (input.size() < 64)
        input.push_back(std::move(event));
    else if (event["kind"].asString() == "up")
        input.back() = std::move(event);
    schedule();
}

void YouTubeView::pointer(const char* kind, mk::Point point, int value)
{
    if (!active || area.empty()) return;
    int x = std::clamp(int((point.x - area.x) * width / area.w), 0, width - 1);
    int y = std::clamp(int((point.y - area.y) * height / area.h), 0, height - 1);
    string name = kind;
    const char* parameter = name == "wheel" ? "delta" : name == "move" ? "buttons" : "clicks";
    queue(Json::object({{"kind", name}, {"x", x}, {"y", y}, {parameter, value}}));
}

void YouTubeView::key(const string& key, bool down, bool shift)
{
    if (key.empty() || key.size() > 20 || !base::utf8Valid(key)) return;
    queue(Json::object({{"kind", "key"}, {"key", key}, {"down", down}, {"shift", shift}}));
}

void YouTubeView::paste(string text)
{
    if (text.empty() || text.size() > 2048 || !base::utf8Valid(text)) return;
    for (char& c : text)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    queue(Json::object({{"kind", "text"}, {"text", std::move(text)}}));
}

void YouTubeView::schedule(int delay)
{
    if (busy || !error.empty()) return;
    if (timer && immediate && !delay && active) return;
    if (timer) mk::stopTimer(timer);
    timer = 0;
    if (!active && !sentActive) return;
    immediate = !delay;
    timer = mk::startTimer(delay, false, [this] {
        timer = 0;
        request();
    });
}

void YouTubeView::request()
{
    auto msg = Json::object({{"w", width}, {"h", height}, {"zoom", percent}, {"active", active}, {"sound", sound},
                            {"events", Json::array(std::move(input))}});
    input.clear();
    bool opening = first;
    if (opening) msg.set("url", url);
    first = false;
    resized = false;
    busy = true;
    sentActive = active;
    auto reply = std::make_shared<Response>();
    std::weak_ptr<int> guard = alive;
    uint64_t start = base::nowMs();
    mk::runAsync(
        [reply, link = channel, packet = msg.dump(), opening] { reply->read(*link, packet, opening); },
        [this, reply, guard, start] {
            if (guard.expired()) return;
            busy = false;
            if (!reply->error.empty()) {
                error = reply->error;
                channel.reset();
                if (onChange) onChange(*this, true);
                return;
            }
            auto& data = reply->data;
            bool metadata = false;
            auto update = [&](auto& previous, const auto& next) {
                if (previous != next) {
                    previous = next;
                    metadata = true;
                }
            };
            if (!data["url"].asString().empty()) update(url, data["url"].asString());
            if (!data["title"].asString().empty()) update(title, data["title"].asString());
            update(audio, data["audio"].asBool());
            update(silent, data["silent"].asBool());
            update(blocked, data["blocked"].asBool());
            update(loading, data["loading"].asBool());
            bool changed = metadata || bool(reply->image);
            if (reply->image) image = std::move(reply->image);
            if (changed || !input.empty()) unchanged = 0;
            else if (unchanged < 32) ++unchanged;

            // Input takes priority. Identical idle frames contain metadata
            // only and the host need not keep capturing a hidden tab.
            int interval = loading ? 75 : audio ? 33 : unchanged >= 16 ? 300 : unchanged >= 5 ? 110 : 40;
            auto elapsed = base::nowMs() - start;
            int delay = resized || !input.empty() || active != sentActive || elapsed >= uint64_t(interval)
                            ? 0 : interval - int(elapsed);
            schedule(delay);
            if (changed && onChange) onChange(*this, metadata);
        });
}
}
