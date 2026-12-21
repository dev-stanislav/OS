// The pages of the gallery; also drawn offscreen by the tests.
#pragma once

#include <minikit/minikit.h>

struct Page {
    const char* name;
    const char* title;
    const char* icon;
    std::unique_ptr<mk::View> (*make)();
    bool scrolls;                       // longer than a small window
};
extern const Page kPages[];
extern const int kPageCount;

// Sidebar and pages, ready to be the content of a window.
std::unique_ptr<mk::View> makeGallery(int page = 0);
