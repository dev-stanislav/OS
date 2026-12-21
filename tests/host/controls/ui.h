// Windows without a server for the tests of the controls.
#pragma once

#include <minikit/minikit.h>

#include "check.h"
#include "core/host.h"
#include "testing.h"

using namespace mk;
namespace ui = mk::testing;

// A fresh window with one view; `begin()` first when the look matters.
template <class T, class... Args>
T* show(Size size, Args&&... args)
{
    auto* w = Window::create({.title = "Test", .size = size});
    T* view = w->setContent<T>(std::forward<Args>(args)...);
    w->show();
    ui::advance(0);
    return view;
}
// Where pictures go: tests/out/controls/<name>.png
std::string picturePath(const std::string& name);
void picture(Window* w, const std::string& name);
