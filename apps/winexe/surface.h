#pragma once
#include "app.h"

namespace winexe
{
class Surface final : public View
{
public:
    Surface(wincompat::Runtime& runtime, std::function<void()> resume);
    void sync();
    View* initialFocus();
    void reset();
    Size measure(Size) override;
    void arrange() override;
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override { mouseMove(e); }
    void focusChanged(bool focused) override;
    bool keyDown(const KeyEvent& e) override;
    void keyUp(const KeyEvent& e) override;
private:
    Point origin() const;
    wincompat::Runtime& run;
    std::function<void()> resume;
    vector<View*> controls;
    vector<unsigned> types;
    uint32_t revision = 0, generation = 0;
};
}
