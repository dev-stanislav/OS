// The views every window has: background, title bar with the window buttons.
#pragma once

#include "private.h"

namespace mk {

class TitleBar : public View {
public:
    explicit TitleBar(Window::Private* d);
    HStack *left, *center, *right;
    // Lamps: 0 close, 1 minimise, 2 maximise.
    int lampCount() const;
    bool lampAvailable(int index) const;
    Rect lampRect(int index) const;
    int lampAt(Point p) const;                  // -1 = none
    void arrange() override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;
    bool hitTest(Point p) const override;
    const char* role() const override { return "titlebar"; }
    std::vector<Part> accessibleParts() const override;
private:
    void paintLamp(Painter& p, int index) const;
    Window::Private* d_;
    int hot_ = -1, pressed_ = -1;
    bool group_ = false;                        // the pointer is over the buttons
};

class WindowFrame : public View {
public:
    explicit WindowFrame(Window::Private* d);
    void arrange() override;
    void paint(Painter& p) override;
    void paintOver(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    bool interceptsAt(Point p) const override;
    Cursor cursorAt(Point p) override;
private:
    uint32_t edgesAt(Point p) const;            // LUMA_EDGE_*
    Window::Private* d_;
};

}  // namespace mk
