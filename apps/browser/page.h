#pragma once
#include <minikit/minikit.h>
#include <http/http.h>
#include "../../lib/web/src/html.h"
#include "../../lib/web/src/layout.h"
#include "../../lib/web/src/url.h"
#include <atomic>
#include <functional>
#include "storage.h"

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

bool sameOrigin(const string& a, const string& b);
struct Hit {
    Rect box;
    string url;
    Element* input = nullptr;
    Element* target = nullptr;
};
struct WebGL;
struct Canvas;
struct Script;
struct ScriptSource {
    Element* element;
    string name, code;
    bool module;
};
struct ScriptRequest {
    string url;
    int id = 0;
};
struct Sheet {
    string url, content;
    Element* owner;
};
struct AppliedSheet {
    const Sheet* external; // immutable after loadAssets()
    string embedded;
    bool operator==(const AppliedSheet&) const = default;
};
struct GradientKey {
    int width, height;
    float curve, cx, cy, range;
    uint32_t from, to;
    bool radial;
    bool operator==(const GradientKey&) const = default;
};
struct GradientTile {
    GradientKey key;
    mk::Image image;
};
struct Page : web::LayoutHost {
    string url, baseUrl, title, error, source;
    string localRoot, documentUrl, storageKey;
    std::shared_ptr<WebStorage> local, session;
    bool secure = false, reader = false, scripted = false;
    int status = 0;
    web::Document doc;
    // A page owns its runtime. Detached nodes outlive layout boxes and all
    // script handles, but are released before the document's atom table.
    std::shared_ptr<Script> script;
    bool allowJS = true, allowInline = true, allowHandlers = true, allowExternal = true, allowConnect = true;
    bool allowEval = true, paused = false, dirty = false, repaint = false, titleChanged = false;
    bool readyPending = false, measurePending = false, dark = false, reducedMotion = false, hidden = false;
    web::MediaEnvironment environment() const { return {width, height, dark, reducedMotion}; }
    int executed = 0, failures = 0, inFlight = 0;
    uint64_t wake = 0, frameWake = 0;
    // Installed on the UI thread after the loader hands off the page.
    std::function<void()> onActivity;
    float viewTop = 0, scrollRequest = -1;
    string navigation, alert;
    vector<string> console;
    vector<ScriptRequest> requests;
    Element* focused = nullptr;
    bool dispatch(const string& kind, Element* target = nullptr, const string& data = {}, int x = 0, int y = 0);
    void message(string text, bool failure = false);
    int requestData(const string& ref, string& body);
    bool queueRequest(const string& ref, int id);
    void setTitle(string text);
    vector<Sheet> styles;
    vector<AppliedSheet> appliedStyles;
    std::map<string, web::ImageResource> resources;
    std::map<Element*, string> values;
    std::map<Element*, std::shared_ptr<Canvas>> canvases;
    std::shared_ptr<WebGL> gpu;
    enum class GraphicsWork { Idle, Waiting, Ready };
    GraphicsWork graphicsWork() const;
    bool serviceGraphics();
    const gfx_surface* graphicsSurface(Element*) const;
    void paintCanvas(mk::Painter&, Element*, Rect);
    std::map<Element*, std::shared_ptr<gfx_svg>> vectors;
    std::unique_ptr<web::StyleEngine> css;
    std::unique_ptr<web::LayoutTree> tree;
    vector<Hit> hits;
    bool hitsDirty = true;
    std::map<string, mk::Image> backgrounds;
    vector<GradientTile> gradients;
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
    float hitTop = 0;
    bool hitScripts = false;
    bool addHit(Rect box, web::Node* node);
    void applyPolicy(const string& content);
    void loadScripts();
    void startScripts(const vector<ScriptSource>& sources);
    void drawBox(mk::Painter&, Box*, float, float, float);
    void paintSurface(mk::Painter&, Box*, Rect);
    void paintGradient(mk::Painter&, const web::Gradient&, Rect, float curve);
    void fragment(mk::Painter&, const web::Fragment&, Rect);
    void image(mk::Painter&, Box*, Rect);
    void decode(string body, const string& type);
    bool fetch(const string& ref, http::Response& response, size_t limit, int timeout);
    enum class Asset { Script, Style, Image, Document };
    string localFile(const string& address, Asset kind) const;
    bool permittedAsset(const string& address) const;
    bool readAsset(const string& address, Asset kind, string& out, size_t limit, int timeout);
    void loadAssets();
};
}
