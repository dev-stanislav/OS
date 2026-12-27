#pragma once
#include <minikit/minikit.h>
#include <http/http.h>
#include "../../lib/web/src/html.h"
#include "../../lib/web/src/layout.h"
#include "../../lib/web/src/url.h"
#include <atomic>

namespace web
{
struct ImageResource {
    mk::Image pixels;
};
}

namespace ripple
{
using mk::Rect;
using std::string;
using std::vector;
using web::Box;
using web::Element;
constexpr auto home = "https://werte.dev/";

struct Hit {
    Rect box;
    string url;
    Element* input = nullptr;
};
struct Sheet {
    string url, content;
};
struct Page : web::LayoutHost {
    string url, baseUrl, title, error, source;
    bool secure = false, reader = false, scripted = false;
    int status = 0;
    web::Document doc;
    vector<Sheet> styles;
    std::map<string, web::ImageResource> resources;
    std::map<Element*, string> values;
    std::map<Element*, std::shared_ptr<gfx_svg>> vectors;
    std::unique_ptr<web::StyleEngine> css;
    std::unique_ptr<web::LayoutTree> tree;
    vector<Hit> hits;
    std::map<string, mk::Image> backgrounds;
    vector<string> needed;
    void loadBackground(const string& source, mk::Image& image);
    void collect(Box* b);
    float width = 0, height = 0, extent = 0;
    std::atomic<bool> cancel{false};
    string hover, find;
    vector<float> found;
    void load(const string& request);
    void layout(float w, float h, bool force = false);
    void paint(mk::Painter& p, float top);
    float anchor(const string& fragment);
    void search(string query);
    string link(web::Node* n) const;
    string resolve(std::string_view ref) const;
    web::ImageResource* imageFor(Element*) override;
    bool imageSize(web::ImageResource*, float*, float*) override;
    std::string controlLabel(Element*) override;
    string submit(Element* el);

private:
    void drawBox(mk::Painter&, Box*, float, float, float);
    void paintSurface(mk::Painter&, Box*, Rect);
    void fragment(mk::Painter&, const web::Fragment&, Rect);
    void image(mk::Painter&, Box*, Rect);
    void decode(string body, const string& type);
    bool fetch(const string& ref, http::Response& response, size_t limit, int timeout);
    void loadAssets();
};
}
