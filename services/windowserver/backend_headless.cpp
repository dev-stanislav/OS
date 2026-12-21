// The display as a picture in memory: for tests, screenshots and benchmarks.
#include "server.h"

namespace ws {

namespace {
class HeadlessBackend : public Backend {
public:
    HeadlessBackend(int w, int h) : w_(w), h_(h) {}
    ~HeadlessBackend() override { freeSurface(front_); }
    const char* name() const override { return "headless"; }
    bool start(Server&, std::string* error) override
    {
        front_ = makeSurface(w_, h_, true);
        if (!front_.pixels) *error = "cannot allocate the frame";
        return front_.pixels != nullptr;
    }
    Rect screen() const override { return Rect(0, 0, w_, h_); }
    void writeRow(int x, int y, int w, const uint32_t* pixels) override
    {
        if (y < 0 || y >= h_ || x < 0 || w <= 0 || x + w > w_) return;
        memcpy(rowOf(front_, y) + x, pixels, (size_t)w * 4);
        rows_ += 1;
    }
    void flush(const Rect&) override {}
    bool setMode(int w, int h) override
    {
        Surface next = makeSurface(w, h, true);
        if (!next.pixels) return false;
        freeSurface(front_);
        front_ = next;
        w_ = w;
        h_ = h;
        return true;
    }
    const Surface* front() const override { return &front_; }

private:
    int w_, h_;
    Surface front_{};
    uint64_t rows_ = 0;
};
}  // namespace

std::unique_ptr<Backend> makeHeadlessBackend(int w, int h)
{
    return std::make_unique<HeadlessBackend>(w, h);
}

}  // namespace ws
