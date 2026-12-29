#pragma once
#include <gfx/gfx.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace paint
{
// Snapshots own their surfaces. A freehand gesture, however long, commits one
// history entry. Document revisions stay distinct after undo followed by an edit.
class Document
{
    using Surface = std::shared_ptr<gfx_surface>;
    struct State {
        Surface image;
        uint64_t revision = 0;
    };
    State current;
    std::vector<State> past, future;
    uint64_t next = 0, saved = 0;
    static Surface blank(int width, int height);
    void trim();
    void commit(Surface nextImage);

public:
    static constexpr int maxPixels = 4096 * 2048;
    Document();
    static bool accepts(int width, int height);
    bool decode(const void* bytes, size_t size, bool replace);
    int width() const { return current.image ? current.image->width : 0; }
    int height() const { return current.image ? current.image->height : 0; }
    const gfx_surface* image() const { return current.image.get(); }
    bool changed() const { return current.revision != saved; }
    uint64_t revision() const { return current.revision; }
    void markSaved(uint64_t version) { saved = version; }
    std::shared_ptr<const gfx_surface> snapshot() const { return current.image; }
    bool canUndo() const { return !past.empty(); }
    bool canRedo() const { return !future.empty(); }
    void undo();
    void redo();
    bool begin();
    gfx_surface* surface() { return current.image.get(); }
    gfx_color pixel(int x, int y) const;
    bool flood(int x, int y, gfx_color color);
    bool resize(int w, int h, bool scale);
    bool crop(gfx_rect area);
    bool transform(bool rotate);
};
}  // namespace paint
