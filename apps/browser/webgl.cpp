// Optional offscreen WebGL transport. JS/DOM and layout stay inside MiniOS.
// The host and guest exchange bounded GLES command lists and DEFLATE frames.
#include "webgl.h"

#include "hostlink.h"
#include <cstdlib>
#include <cstring>
#include <pthread.h>

namespace ripple
{
namespace
{
constexpr size_t maxCommands = 512 << 10, maxBlob = 4 << 20, maxQueue = 8 << 20;

struct Reply {
    string text;
    unsigned width = 0, height = 0;
    std::unique_ptr<uint8_t, decltype(&free)> pixels{nullptr, free};
};

struct Connection : HostLink {
    bool exchange(string& request, Reply& response, bool pixels)
    {
        auto until = base::nowMs() + 3500;
        uint32_t header[4];
        if (!transfer(request.data(), request.size(), true, until) ||
            !transfer(header, sizeof(header), false, until))
            return false;
        request.clear();
        auto bytes = header[0], compressed = header[1];
        if (!bytes || bytes > maxCommands || pixels != (compressed != 0) || compressed > (6u << 20)) return false;
        response.text.resize(bytes);
        if (!transfer(response.text.data(), bytes, false, until)) return false;
        if (!pixels) return true;
        auto w = response.width = header[2], h = response.height = header[3];
        if (!w || !h || w > 1600 || h > 1200 || w * h > 1600 * 900) return false;
        string data(compressed, '\0');
        if (!transfer(data.data(), compressed, false, until)) return false;
        response.pixels.reset(static_cast<uint8_t*>(gfx_inflate_exact(data.data(), data.size(), w * h * 4)));
        return response.pixels != nullptr;
    }
};

void enqueue(string& packet, const char* json, size_t length, const void* data = nullptr, size_t size = 0)
{
    uint32_t header[] = {uint32_t(length), uint32_t(size)};
    packet.append(reinterpret_cast<const char*>(header), sizeof(header));
    packet.append(json, length);
    if (size) packet.append(static_cast<const char*>(data), size);
}

// A synchronous shader query can overtake a scheduled worker. In that case
// finish the older frame first, exactly once, to preserve command ordering.
struct Frame {
    std::shared_ptr<Connection> link;
    string request;
    mk::Image image;
    bool alpha = true, premultiplied = true;
    std::atomic<bool> done{false};
    pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    ~Frame() { pthread_mutex_destroy(&lock); }
    void run()
    {
        pthread_mutex_lock(&lock);
        if (!done.load()) {
            Reply reply;
            if (link->exchange(request, reply, true)) convert(reply);
            done.store(true);
        }
        pthread_mutex_unlock(&lock);
    }
    void convert(Reply& reply)
    {
        // Presentation frames are already top-down BGRA. Adopt the
        // inflater allocation instead of zeroing and copying another frame.
        auto* surface = static_cast<gfx_surface*>(malloc(sizeof(gfx_surface)));
        if (!surface) return;
        auto* pixels = reinterpret_cast<uint32_t*>(reply.pixels.release());
        *surface = gfx_surface_wrap(pixels, int(reply.width), int(reply.height), int(reply.width), !alpha);
        surface->owned = true;
        if (!premultiplied)
            for (size_t i = 0; i < reply.width * reply.height; ++i) pixels[i] = gfx_premultiply(pixels[i]);
        image = mk::Image(surface);
    }
};
}

struct WebGL {
    std::shared_ptr<Connection> link = std::make_shared<Connection>();
    Element* element = nullptr;
    bool lost = false, dirty = false, alpha = true, premultiplied = true;
    string packet;
    std::shared_ptr<Frame> pending;
    mk::Image current;

    void fail(Page& page)
    {
        if (!lost) page.message("WebGL — втрачено з’єднання з графічним драйвером", true);
        lost = true;
        packet.clear();
        link.reset();
    }
    void collect(Page& page)
    {
        if (!pending) return;
        pending->run();
        if (!pending->image)
            fail(page);
        else {
            current = pending->image;
            page.repaint = true;
        }
        pending.reset();
    }
};

bool graphicsAvailable() { return Endpoint(Helper::Graphics).port != 0; }

Page::GraphicsWork Page::graphicsWork() const
{
    if (!gpu || gpu->lost) return GraphicsWork::Idle;
    if (gpu->pending) return gpu->pending->done.load() ? GraphicsWork::Ready : GraphicsWork::Waiting;
    return gpu->dirty ? GraphicsWork::Ready : GraphicsWork::Idle;
}

bool Page::serviceGraphics()
{
    if (!gpu || gpu->lost) return false;
    auto& context = *gpu;
    if (context.pending && context.pending->done.load()) context.collect(*this);
    if (context.lost || context.pending || !context.dirty) return context.pending != nullptr;
    auto job = std::make_shared<Frame>();
    job->link = context.link;
    job->alpha = context.alpha;
    job->premultiplied = context.premultiplied;
    job->request.swap(context.packet);
    const char* frame = context.alpha ? "[[\"frame\",0]]" : "[[\"frame\",1]]";
    enqueue(job->request, frame, strlen(frame));
    context.pending = job;
    context.dirty = false;
    mk::runAsync([job] { job->run(); }, onActivity);
    return true;
}

const gfx_surface* Page::graphicsSurface(Element* el) const
{
    return gpu && gpu->element == el ? gpu->current.surface() : nullptr;
}

JSValue webGLCommand(Page& page, JSContext* ctx, Element* el, const string& op, JSValueConst source, JSValueConst blob)
{
    if (!el || !el->is(web::T_canvas)) return JS_NULL;
    if (op == "open" || op == "opaque" || op == "straight") {
        if (page.gpu || page.canvases.count(el)) return JS_NULL;
        Endpoint host(Helper::Graphics);
        auto driver = std::make_shared<WebGL>();
        if (!driver->link->open(host)) return JS_NULL;
        driver->alpha = op != "opaque";
        driver->premultiplied = op != "straight";
        driver->element = el;
        driver->packet = host.hello;
        page.gpu = driver;
    }
    if (!page.gpu || page.gpu->element != el || page.gpu->lost) return JS_NULL;
    auto& g = *page.gpu;
    if (op == "state") return JS_TRUE;
    if (!JS_IsString(source)) return JS_NULL;
    size_t size = 0;
    const uint8_t* data = nullptr;
    if (!JS_IsUndefined(blob) && !JS_IsNull(blob)) {
        data = JS_GetArrayBuffer(ctx, &size, blob);
        if (!data && JS_HasException(ctx)) return JS_EXCEPTION;
    }
    size_t length = 0;
    const char* json = JS_ToCStringLen(ctx, &length, source);
    if (!json) return JS_EXCEPTION;
    bool room = length && length <= maxCommands && size <= maxBlob && g.packet.size() + size + length + 8 <= maxQueue;
    if (room) enqueue(g.packet, json, length, data, size);
    JS_FreeCString(ctx, json);
    if (!room) {
        g.fail(page);
        return JS_NULL;
    }
    if (op == "queue" || op == "draw") {
        if (op == "draw") g.dirty = true;
        return JS_TRUE;
    }
    g.collect(page);
    Reply reply;
    if (g.lost || !g.link->exchange(g.packet, reply, op == "pixels")) {
        g.fail(page);
        return JS_NULL;
    }
    if (op == "pixels") return JS_NewArrayBufferCopy(ctx, reply.pixels.get(), reply.width * reply.height * 4);
    return JS_NewStringLen(ctx, reply.text.data(), reply.text.size());
}
}
