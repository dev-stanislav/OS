#pragma once
#include "app.h"

namespace winexe
{
class CommandBar final : public View
{
public:
    CommandBar(wincompat::Runtime& runtime, std::function<void()> resume)
        : run(runtime), resume(std::move(resume)) { setVisible(false); }

    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseLeave() override;

private:
    wincompat::Runtime& run;
    std::function<void()> resume;
    int hot = -1;
    Rect itemRect(unsigned item) const;
    int indexAt(Point pos) const;
    const wincompat::Menu* lookup(unsigned id) const;
    vector<MenuItem> items(unsigned handle, unsigned depth);
};
}
