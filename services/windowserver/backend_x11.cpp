// Luma is the desktop window on the Linux live image. External X clients
// keep their own native windows, rendering contexts and input focus.
#ifdef MINIOS_X11
#include "server.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <xcb/xcb.h>

namespace ws {
namespace {
class X11Backend final : public Backend {
    xcb_connection_t* connection = nullptr;
    xcb_window_t window = XCB_NONE;
    xcb_gcontext_t gc = XCB_NONE;
    Surface frame{};
    int width = 0, height = 0, rows = 1;
    bool keys[256]{};
    bool buttons[6]{};

    xcb_atom_t atom(const char* name)
    {
        auto cookie = xcb_intern_atom(connection, 0, std::strlen(name), name);
        auto* reply = xcb_intern_atom_reply(connection, cookie, nullptr);
        xcb_atom_t value = reply ? reply->atom : XCB_ATOM_NONE;
        std::free(reply);
        return value;
    }

    // WindowServer draws its own cursor. Hide the X cursor on this window
    // only, leaving it visible in Telegram, Steam and the other X clients.
    void hideCursor()
    {
        auto mask = xcb_generate_id(connection);
        auto cursor = xcb_generate_id(connection);
        auto pen = xcb_generate_id(connection);
        xcb_create_pixmap(connection, 1, mask, window, 1, 1);
        uint32_t black = 0;
        xcb_create_gc(connection, pen, mask, XCB_GC_FOREGROUND, &black);
        xcb_rectangle_t dot{0, 0, 1, 1};
        xcb_poly_fill_rectangle(connection, mask, pen, 1, &dot);
        xcb_create_cursor(connection, cursor, mask, mask, 0, 0, 0, 0, 0, 0, 0, 0);
        xcb_change_window_attributes(connection, window, XCB_CW_CURSOR, &cursor);
        xcb_free_gc(connection, pen);
        xcb_free_cursor(connection, cursor);
        xcb_free_pixmap(connection, mask);
    }

    void releaseInput(Server& server)
    {
        server.superTap = false;
        server.layoutArmed = false;
        for (unsigned i = 0; i < 256; i++) {
            if (keys[i]) server.inputKey(i, false);
            keys[i] = false;
        }
        for (unsigned i = 1; i < 6; i++) {
            if (buttons[i]) server.inputButton(i, false);
            buttons[i] = false;
        }
    }

public:
    ~X11Backend() override
    {
        freeSurface(frame);
        if (connection) xcb_disconnect(connection);
    }
    const char* name() const override { return "x11"; }
    Rect screen() const override { return Rect(0, 0, width, height); }
    int inputFd() const override { return xcb_get_file_descriptor(connection); }

    bool start(Server&, std::string* error) override
    {
        int index;
        connection = xcb_connect(nullptr, &index);
        if (!connection || xcb_connection_has_error(connection)) {
            *error = "cannot connect to the X display";
            return false;
        }
        auto* setup = xcb_get_setup(connection);
        auto monitors = xcb_setup_roots_iterator(setup);
        while (monitors.rem && index-- > 0) xcb_screen_next(&monitors);
        auto* root = monitors.data;
        if (!monitors.rem || root->root_depth != 24 || setup->image_byte_order != XCB_IMAGE_ORDER_LSB_FIRST) {
            *error = "the live desktop requires a little-endian 24-bit TrueColor screen";
            return false;
        }
        width = root->width_in_pixels;
        height = root->height_in_pixels;
        int room = int(setup->maximum_request_length) * 4 - 64;
        if (width < 320 || width > 16384 || height < 200 || height > 16384 || width * 4 > room) {
            *error = "unsupported X display dimensions";
            return false;
        }
        rows = std::max(1, room / (width * 4));
        frame = makeSurface(width, height, true);
        if (!frame.pixels) {
            *error = "cannot allocate the X display buffer";
            return false;
        }

        window = xcb_generate_id(connection);
        uint32_t events = XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE |
                          XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE |
                          XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_EXPOSURE |
                          XCB_EVENT_MASK_FOCUS_CHANGE | XCB_EVENT_MASK_STRUCTURE_NOTIFY;
        // Let the window manager place the desktop in its bottom layer.
        // An override-redirect window can cover newly mapped X clients.
        uint32_t values[] = {root->black_pixel, events};
        auto create = xcb_create_window_checked(connection, root->root_depth, window, root->root,
            0, 0, width, height, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, root->root_visual,
            XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, values);
        if (auto* failure = xcb_request_check(connection, create)) {
            std::free(failure);
            *error = "X refused the desktop window";
            return false;
        }
        xcb_atom_t type = atom("_NET_WM_WINDOW_TYPE_DESKTOP");
        xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window, atom("_NET_WM_WINDOW_TYPE"),
                            XCB_ATOM_ATOM, 32, 1, &type);
        xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_NAME,
                            XCB_ATOM_STRING, 8, 4, "Luma");
        // The shell owns these two strips. Reserve them for maximised X
        // clients without applying a global top margin to the desktop.
        uint32_t strut[] = {0, 0, 31, 94, 0, 0, 0, 0, 0, uint32_t(width - 1), 0, uint32_t(width - 1)};
        xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window, atom("_NET_WM_STRUT_PARTIAL"),
                            XCB_ATOM_CARDINAL, 32, 12, strut);
        const char windowClass[] = "luma\0Luma";
        xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_CLASS,
                            XCB_ATOM_STRING, 8, sizeof(windowClass), windowClass);
        gc = xcb_generate_id(connection);
        xcb_create_gc(connection, gc, window, 0, nullptr);
        hideCursor();
        xcb_map_window(connection, window);
        xcb_flush(connection);
        return true;
    }

    void writeRow(int x, int y, int w, const uint32_t* pixels) override
    {
        if (y < 0 || y >= height || x < 0 || w < 1 || w > width - x) return;
        std::memcpy(rowOf(frame, y) + x, pixels, size_t(w) * 4);
    }

    void flush(const Rect& bounds) override
    {
        // Scanlines are contiguous. Bound each request by the server's
        // negotiated size without requiring BIG-REQUESTS or shared memory.
        int bottom = std::min(height, bounds.y + bounds.h);
        for (int y = std::max(0, bounds.y); y < bottom; y += rows) {
            int count = std::min(rows, bottom - y);
            xcb_put_image(connection, XCB_IMAGE_FORMAT_Z_PIXMAP, window, gc, width, count, 0, y,
                          0, 24, width * count * 4, reinterpret_cast<const uint8_t*>(rowOf(frame, y)));
        }
        xcb_flush(connection);
    }

    void readInput(Server& server) override
    {
        while (auto* event = xcb_poll_for_event(connection)) {
            unsigned type = event->response_type & 0x7f;
            if (type == XCB_MAP_NOTIFY) {
                xcb_set_input_focus(connection, XCB_INPUT_FOCUS_POINTER_ROOT, window, XCB_CURRENT_TIME);
            } else if (type == XCB_MOTION_NOTIFY) {
                auto* motion = reinterpret_cast<xcb_motion_notify_event_t*>(event);
                server.inputPosition(motion->event_x, motion->event_y);
            } else if (type == XCB_BUTTON_PRESS || type == XCB_BUTTON_RELEASE) {
                auto* mouse = reinterpret_cast<xcb_button_press_event_t*>(event);
                bool down = type == XCB_BUTTON_PRESS;
                server.inputPosition(mouse->event_x, mouse->event_y);
                if (down)
                    xcb_set_input_focus(connection, XCB_INPUT_FOCUS_POINTER_ROOT, window, mouse->time);
                unsigned b = mouse->detail;
                if (b >= 4 && b <= 7) {
                    if (down) server.inputScroll((b == 4) - (b == 5), (b == 7) - (b == 6));
                } else {
                    unsigned code = b == 1 ? 1 : b == 3 ? 2 : b == 2 ? 3 : b == 8 ? 4 : b == 9 ? 5 : 0;
                    if (code && buttons[code] != down) {
                        buttons[code] = down;
                        server.inputButton(code, down);
                    }
                }
            } else if (type == XCB_KEY_PRESS || type == XCB_KEY_RELEASE) {
                auto* key = reinterpret_cast<xcb_key_press_event_t*>(event);
                // The live Xorg configuration uses the evdev XKB keycodes.
                int code = int(key->detail) - 8;
                bool down = type == XCB_KEY_PRESS;
                if (code > 0 && keys[code] != down) {
                    keys[code] = down;
                    server.inputKey(code, down);
                }
            } else if (type == XCB_FOCUS_OUT) releaseInput(server);
            else if (type == XCB_EXPOSE) {
                auto* area = reinterpret_cast<xcb_expose_event_t*>(event);
                flush(Rect(area->x, area->y, area->width, area->height));
            } else if (type == XCB_DESTROY_NOTIFY) server.quitRequested = true;
            std::free(event);
        }
        xcb_flush(connection);
        if (xcb_connection_has_error(connection)) server.quitRequested = true;
    }
};
} // namespace

std::unique_ptr<Backend> makeX11Backend()
{
    return std::make_unique<X11Backend>();
}
} // namespace ws
#endif
