// The real thing: /dev/fb0 and /dev/input of MiniOS.
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <minios/fb.h>
#include <minios/input.h>

#include <base/system.h>

#include "server.h"

namespace ws {

namespace {
class DeviceBackend : public Backend {
public:
    ~DeviceBackend() override
    {
        // Hand the keyboard and the display back to the text console.
        if (in_ >= 0) {
            ioctl(in_, INPUT_GRAB, 0);
            close(in_);
        }
        unmap();
        if (fb_ >= 0) {
            ioctl(fb_, FBIO_RELEASE, 0);
            close(fb_);
        }
    }
    const char* name() const override { return info_.driver[0] ? info_.driver : "framebuffer"; }

    bool start(Server&, std::string* error) override
    {
#ifndef __minios__
        // On the build machine /dev/fb0 is somebody else's device with other
        // ioctl numbers: never touch it.
        *error = "the device backend needs MiniOS; use --headless WxH";
        return false;
#else
        fb_ = open("/dev/fb0", O_RDWR | O_CLOEXEC);
        if (fb_ < 0) {
            *error = std::string("cannot open /dev/fb0: ") + strerror(errno);
            return false;
        }
        if (ioctl(fb_, FBIO_ACQUIRE, 0) < 0) base::logError("FBIO_ACQUIRE: %s", strerror(errno));
        if (!query(error) || !map(error)) return false;
        in_ = open("/dev/input", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (in_ < 0) base::logError("cannot open /dev/input: %s (no keyboard, no mouse)", strerror(errno));
        else if (ioctl(in_, INPUT_GRAB, 1) < 0) base::logError("INPUT_GRAB: %s", strerror(errno));
        return true;
#endif
    }

    Rect screen() const override { return Rect(0, 0, (int)info_.width, (int)info_.height); }

    void writeRow(int x, int y, int w, const uint32_t* px) override
    {
        if (!map_ || y < 0 || x < 0 || w <= 0 || (uint32_t)y >= info_.height || (uint32_t)(x + w) > info_.width)
            return;
        uint8_t* d = map_ + (size_t)y * info_.pitch + (size_t)x * (info_.bpp / 8);
        if (direct_) {
            memcpy(d, px, (size_t)w * 4);
        } else if (info_.bpp == 32) {
            uint32_t* o = (uint32_t*)d;
            for (int i = 0; i < w; i++)
                o[i] = ((px[i] >> 16) & 0xff) << info_.red_shift | ((px[i] >> 8) & 0xff) << info_.green_shift |
                       (px[i] & 0xff) << info_.blue_shift;
        } else if (info_.bpp == 24) {
            for (int i = 0; i < w; i++, d += 3) {
                uint32_t v = ((px[i] >> 16) & 0xff) << info_.red_shift | ((px[i] >> 8) & 0xff) << info_.green_shift |
                             (px[i] & 0xff) << info_.blue_shift;
                d[0] = (uint8_t)v, d[1] = (uint8_t)(v >> 8), d[2] = (uint8_t)(v >> 16);
            }
        } else {                        // 16 bits: 5-6-5 at the announced positions
            uint16_t* o = (uint16_t*)d;
            for (int i = 0; i < w; i++)
                o[i] = (uint16_t)(((px[i] >> 19) & 0x1f) << info_.red_shift | ((px[i] >> 10) & 0x3f) << info_.green_shift |
                                  ((px[i] >> 3) & 0x1f) << info_.blue_shift);
        }
    }

    void flush(const Rect& b) override
    {
        if (!(info_.flags & FB_FLAG_NEEDS_FLUSH) || b.empty()) return;
        struct fb_rect r = {(uint32_t)b.x, (uint32_t)b.y, (uint32_t)b.w, (uint32_t)b.h};
        ioctl(fb_, FBIO_FLUSH, &r);
    }

    int inputFd() const override { return in_; }

    void readInput(Server& s) override
    {
        struct input_event ev[64];
        for (int round = 0; round < 16; round++) {
            ssize_t n = read(in_, ev, sizeof(ev));
            if (n < (ssize_t)sizeof(ev[0])) break;
            for (size_t i = 0; i < (size_t)n / sizeof(ev[0]); i++) handle(s, ev[i]);
            if ((size_t)n < sizeof(ev)) break;
        }
        motion(s);
    }

    bool setMode(int w, int h) override
    {
        if (!(info_.flags & FB_FLAG_MODESET)) return false;
        struct fb_mode best {};
        for (uint32_t i = 0; i < 256; i++) {
            struct fb_mode m {};
            m.refresh = i;              // in: the index
            if (ioctl(fb_, FBIO_GETMODE, &m) < 0) break;
            if ((int)m.width == w && (int)m.height == h && m.bpp >= best.bpp && m.bpp <= 32) best = m;
        }
        if (!best.width) return false;
        struct fb_info old = info_;
        unmap();
        std::string error;
        if (ioctl(fb_, FBIO_SETMODE, &best) < 0 || !query(&error) || !map(&error)) {
            base::logError("mode %dx%d failed: %s", w, h, error.empty() ? strerror(errno) : error.c_str());
            // Whatever the driver is in now is what we have to live with.
            if (!query(&error) || !map(&error)) info_ = old;
            return map_ && (int)info_.width == w && (int)info_.height == h;
        }
        return true;
    }

    void setLeds(unsigned leds) override
    {
        if (in_ >= 0) ioctl(in_, INPUT_SETLEDS, leds);
    }
    void blank(bool on) override { ioctl(fb_, FBIO_BLANK, on ? 1 : 0); }

private:
    bool query(std::string* error)
    {
        struct fb_info info {};
        if (ioctl(fb_, FBIO_GETINFO, &info) < 0) {
            *error = std::string("FBIO_GETINFO: ") + strerror(errno);
            return false;
        }
        bool depth = info.bpp == 32 || info.bpp == 24 || info.bpp == 16;
        if (!info.width || !info.height || info.width > 16384 || info.height > 16384 || !depth ||
            info.pitch < info.width * (info.bpp / 8) || info.red_shift > 24 || info.green_shift > 24 ||
            info.blue_shift > 24) {
            *error = "the display reports a mode we cannot draw to";
            return false;
        }
        info.driver[sizeof(info.driver) - 1] = 0;
        info_ = info;
        direct_ = info.bpp == 32 && info.red_shift == 16 && info.green_shift == 8 && info.blue_shift == 0;
        return true;
    }
    bool map(std::string* error)
    {
        uint64_t need = (uint64_t)info_.pitch * info_.height;
        if (info_.map_size < need) {
            *error = "the display memory is smaller than its mode";
            return false;
        }
        void* p = mmap(nullptr, (size_t)need, PROT_READ | PROT_WRITE, MAP_SHARED, fb_, 0);
        if (p == MAP_FAILED) {
            *error = std::string("cannot map the display: ") + strerror(errno);
            return false;
        }
        map_ = (uint8_t*)p;
        mapSize_ = (size_t)need;
        return true;
    }
    void unmap()
    {
        if (map_) munmap(map_, mapSize_);
        map_ = nullptr;
    }
    void motion(Server& s)
    {
        if (hasAbs_) s.inputPosition(absX_ * (double)info_.width / 65536.0, absY_ * (double)info_.height / 65536.0);
        if (relX_ || relY_) s.inputMotion(relX_, relY_);
        hasAbs_ = false;
        relX_ = relY_ = 0;
    }
    void handle(Server& s, const struct input_event& e)
    {
        switch (e.type) {
        case EV_REL:
            if (e.code == REL_X) relX_ += e.value;
            else if (e.code == REL_Y) relY_ += e.value;
            else if (e.code == REL_WHEEL) motion(s), s.inputScroll(e.value, 0);
            else if (e.code == REL_HWHEEL) motion(s), s.inputScroll(0, e.value);
            break;
        case EV_ABS:
            if (e.code == ABS_X) absX_ = clampv(e.value, 0, 65535), hasAbs_ = true;
            else if (e.code == ABS_Y) absY_ = clampv(e.value, 0, 65535), hasAbs_ = true;
            break;
        case EV_KEY:
            motion(s);                  // a click happens where the pointer has got to
            if (e.code >= BTN_LEFT && e.code <= BTN_EXTRA) s.inputButton(e.code - BTN_LEFT + 1u, e.value != 0);
            else if (e.value != 2) s.inputKey(e.code, e.value != 0);    // repeats are made by the server
            break;
        case EV_SYN: motion(s); break;
        case EV_DEVICE: info("input device %s", e.value ? "connected" : "removed"); break;
        default: break;
        }
    }

    int fb_ = -1, in_ = -1;
    struct fb_info info_ {};
    uint8_t* map_ = nullptr;
    size_t mapSize_ = 0;
    bool direct_ = false;
    double relX_ = 0, relY_ = 0;
    int absX_ = 0, absY_ = 0;
    bool hasAbs_ = false;
};
}  // namespace

std::unique_ptr<Backend> makeDeviceBackend()
{
    return std::make_unique<DeviceBackend>();
}

}  // namespace ws
