// Screen pixels never leave the logged-in session. Only Luma has capture rights.
#include "desktop.h"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <unistd.h>

namespace luma
{
namespace
{
bool saving;
unsigned sequence;

struct Snapshot {
    string path, png, error;

    void write(const Image& image)
    {
        void* bytes = nullptr;
        size_t amount = 0;
        if (!gfx_image_encode_png(image.surface(), &bytes, &amount)) {
            error = "Не вдалося створити PNG.";
            return;
        }
        png.assign(static_cast<const char*>(bytes), amount);
        free(bytes);
        auto directory = base::userDir("Pictures");
        if (!base::makeDirs(directory)) {
            error = base::errorText(errno);
            return;
        }
        time_t now = time(nullptr);
        tm t{};
        localtime_r(&now, &t);
        auto name = base::format("Screenshot-%04d-%02d-%02d-%02d%02d%02d.png", t.tm_year + 1900, t.tm_mon + 1,
                                 t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
        path = base::pathJoin(directory, base::uniqueName(directory, name));
        int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0) {
            error = base::errorText(errno);
            return;
        }
        size_t pos = 0;
        while (pos < png.size()) {
            auto n = ::write(fd, png.data() + pos, png.size() - pos);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                error = base::errorText(n < 0 ? errno : EIO);
                break;
            }
            pos += n;
        }
        if (close(fd) && error.empty()) error = base::errorText(errno);
        if (!error.empty()) unlink(path.c_str());
    }
};
void saveShot(Image frame)
{
    if (!frame) {
        message("Знімок екрана", "Не вдалося отримати зображення.");
        return;
    }
    saving = true;
    auto shot = std::make_shared<Snapshot>();
    runAsync([shot, frame] { shot->write(frame); }, [shot, request = sequence] {
        saving = false;
        if (request != sequence) return;
        if (!shot->error.empty()) {
            message("Знімок екрана", shot->error);
            return;
        }
        auto data = DataBundle::files({shot->path});
        data.set("image/png", std::move(shot->png));
        clipboard::set(std::move(data));
        screenshotToast(shot->path);
    });
}

// The saved crop uses the captured pixels, never the overlay, cursor or shadow.
class Snipper final : public View
{
    Image frame;
    Point from{}, to{};
    bool selecting = false;

    Rect selection() const
    {
        return {std::min(from.x, to.x), std::min(from.y, to.y),
                std::abs(from.x - to.x), std::abs(from.y - to.y)};
    }
    Rect pixels() const
    {
        auto r = selection();
        float sx = frame.width() / bounds().w, sy = frame.height() / bounds().h;
        float x = std::floor(r.x * sx), y = std::floor(r.y * sy);
        return {x, y, std::min(float(frame.width()), std::round(r.right() * sx)) - x,
                std::min(float(frame.height()), std::round(r.bottom() * sy)) - y};
    }
    Point clamp(Point p) const
    {
        return {std::clamp(p.x, 0.f, bounds().w), std::clamp(p.y, 0.f, bounds().h)};
    }

public:
    explicit Snipper(Image image) : frame(std::move(image)) { cursor = Cursor::Crosshair; }
    void paint(Painter& p) override
    {
        auto r = selection();
        p.image(frame, bounds());
        p.fill(bounds(), 0x7905152b);
        if (!selecting || r.empty()) {
            Rect card{bounds().center().x - 225, 55, 450, 50};
            p.fill(card, 25, 0xed162338);
            p.icon("symbols/screenshot", {card.x + 16, card.y + 13, 24, 24}, 0xff90d1ff);
            p.text("Виділіть ділянку    ·    Enter — весь екран    ·    Esc — вихід",
                   card.inset({41, 0, 8, 0}), theme().bodyStrong, 0xffffffff, TextAlign::Center);
            return;
        }
        p.save();
        p.clip(r);
        p.image(frame, bounds());
        p.restore();
        p.stroke(r, 0, 1.5, 0xffffffff);
        auto size = pixels();
        Rect info{std::clamp(r.center().x - 61, 4.f, bounds().w - 126), r.y > 39 ? r.y - 36 : r.y + 6, 122, 28};
        p.fill(info, 14, 0xe2111f35);
        p.text(base::format("%d × %d", int(size.w), int(size.h)), info, theme().bodyStrong, 0xffffffff, TextAlign::Center);
    }
    bool mouseDown(const MouseEvent& e) override
    {
        if (e.button != 1) {
            dismissOverlay();
            return true;
        }
        from = to = clamp(e.pos);
        selecting = true;
        invalidate();
        return true;
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if (!selecting) return;
        to = clamp(e.pos);
        invalidate();
    }
    void mouseUp(const MouseEvent& e) override
    {
        if (!selecting) return;
        selecting = false;
        to = clamp(e.pos);
        Rect r = pixels();
        if (r.w < 2 || r.h < 2) {
            invalidate();
            return;
        }
        auto* surface = gfx_surface_create(int(r.w), int(r.h));
        if (surface) {
            auto* src = frame.surface();
            for (int y = 0; y < surface->height; y++)
                memcpy(surface->pixels + y * surface->stride,
                       src->pixels + (int(r.y) + y) * src->stride + int(r.x), surface->width * sizeof(uint32_t));
        }
        dismissOverlay();
        saveShot(Image(surface));
    }
};

void chooseArea(const Image& frame)
{
    auto* w = ui.overlay = shell::createSurface(LUMA_KIND_OVERLAY, {0, 0, ui.screen.w, ui.screen.h}, "Знімок");
    w->setContent<Snipper>(frame);
    w->onKey = [frame](const KeyEvent& e) {
        if (e.code == KEY_ENTER || e.code == KEY_ESC) {
            Image copy = frame;
            dismissOverlay();
            if (e.code == KEY_ENTER) saveShot(copy);
        }
        return true;
    };
    w->onClosed = [w] {
        if (ui.overlay == w) ui.overlay = nullptr;
    };
    w->onDeactivate = [w] {
        if (ui.overlay == w) dismissOverlay();
    };
    w->show();
}
}
void cancelScreenshot()
{
    ++sequence;
}
void takeScreenshot(Shot mode)
{
    if (saving) return;
    dismissOverlay();
    dismissToast();
    hidePreviews();
    // Let the dismissals reach the compositor before freezing the screen.
    startTimer(165, false, [request = ++sequence, mode] {
        if (sequence != request || ui.overlay) return;
        uint32_t window = 0;
        if (mode == Shot::Window) {
            for (auto& w : shell::windows())
                if (w.kind == LUMA_KIND_NORMAL && w.focused() && !w.minimized()) {
                    window = w.id;
                    break;
                }
            if (!window) {
                message("Знімок вікна", "Спочатку виберіть вікно програми.");
                return;
            }
        }
        shell::capture(window, {}, false, [request, mode](Image frame) {
            if (sequence != request || ui.overlay) return;
            if (frame && mode == Shot::Area) chooseArea(frame);
            else saveShot(frame);
        });
    });
}
}
