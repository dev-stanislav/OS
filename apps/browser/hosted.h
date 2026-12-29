#pragma once
#include <minikit/minikit.h>
#include "hostlink.h"

namespace ripple
{
// Nonempty only for sites supported by the Windows companion. Plain HTTP is upgraded.
std::string hostedUrl(const std::string& url);
std::string hostedName(const std::string& url);

// The UI owns one of these per tab. No network or frame decoding on the
// main thread. At most one request is outstanding, including while resizing.
class HostedView
{
public:
    explicit HostedView(std::string initial);
    ~HostedView();
    std::function<void(HostedView&, bool)> onChange; // true if metadata changed
    const std::string site;
    std::string url, title, error;
    bool active = false, audio = false, blocked = false, loading = true;
    bool sound = false, silent = false;
    mk::Image image;
    void sync(mk::Rect rect, float zoom, bool visible);
    void pointer(const char* kind, mk::Point point, int value);
    void key(const std::string& key, bool down, bool shift);
    void paste(std::string text);
    void toggleSound();

private:
    std::shared_ptr<int> alive = std::make_shared<int>(0);
    std::shared_ptr<HostLink> channel = std::make_shared<HostLink>();
    std::vector<base::Json> input;
    mk::Rect area;
    int width = 0, height = 0, percent = 100, timer = 0;
    unsigned unchanged = 0;
    bool first = true, sentActive = false, busy = false, resized = false, immediate = false;
    void queue(base::Json event);
    void schedule(int delay = 0);
    void request();
};
}
