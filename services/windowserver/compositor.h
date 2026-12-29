// Retained-scene compositor.
//
// Every frame the server describes what should be on screen as a list of nodes
// (bottom to top).  The compositor compares it with the list of the previous
// frame, turns the differences and the committed client damage into a damage
// region, composes only that region into a buffer in ordinary memory, and
// copies it to the display.  See docs/WINDOWSERVER.md, "Composition".
#pragma once

#include <unordered_map>

#include "server.h"

namespace ws {

class Compositor {
public:
    explicit Compositor(Server& server);
    ~Compositor();
    void resize(int w, int h);

    void damageWindow(Window* w, const Rect& local);    // committed pixels changed
    void damageAll();
    void dropCaches(Window* w);
    void windowGone(Window* w);

    // Builds the scene and brings the screen up to date.  False = nothing changed.
    bool frame(Nanos t);
    bool pending() const { return full_ || !content_.empty() || cursorDirty_; }
    void visibility(const std::vector<Node>& scene, std::vector<bool>& out) const;

    // The window alone with its shape applied (premultiplied alpha).
    Surface snapshot(Window* w);
    // What is on the display, with or without the pointer.
    void copyScreen(Surface& out, bool withCursor) const;

    void setCursor(const Surface* image, int hotX, int hotY);   // null hides it
    void moveCursor(int x, int y);
    void presentCursor() { if (cursorDirty_) present(Region()); }

    // Composes everything again from scratch and compares with what incremental
    // updates produced.  For tests; leaves a correct screen either way.
    bool verify();

    const Surface& back() const { return back_; }
    double lastMs = 0, averageMs = 0;   // composition time of the last frames
    uint64_t frames = 0;
    long lastArea = 0;                  // pixels composed by the last frame
    uint64_t blurUpdates = 0;           // backdrop caches brought up to date (tests)
    std::vector<float> history;         // composition times in ms, newest last (at most 4096)

private:
    struct Record {
        Rect r;
        int level;                      // index of the node that changed, -1 = unknown
    };
    struct Content {
        uint64_t key;
        Rect local;
    };
    void bounds(Node& n) const;
    Region opaqueRegion(const Node& n) const;
    void prepareCaches(std::vector<Record>& records);
    bool directUpdate(const Region& damage);
    void render(const std::vector<Record>& records, Region* damageOut);
    void updateCaches(const Node& n);
    void drawNode(Surface& dst, const Node& n, const Rect& clip, int ox, int oy, bool decorations);
    void drawContent(Surface& dst, const Node& n, const Rect& clip, int ox, int oy);
    void present(const Region& damage);
    Rect cursorRect() const;
    int blurFactor() const;

    Server& s_;
    Surface back_{};
    std::vector<Node> scene_, prev_;
    std::vector<Content> content_;
    bool full_ = true;

    const Surface* cursor_ = nullptr;
    int cursorX_ = 0, cursorY_ = 0, hotX_ = 0, hotY_ = 0;
    Rect cursorShown_;                  // where the display has a pointer drawn
    bool cursorDirty_ = false;
    std::vector<uint32_t> line_, ext_;
    std::vector<uint8_t> cov_, cov2_;
};

}  // namespace ws
