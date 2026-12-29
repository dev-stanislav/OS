#include "page.h"
#include "../../lib/web/src/encoding.h"
#include <cmath>
#include <ctime>
#include <cstdlib>
#include <limits.h>

namespace ripple
{
namespace
{
constexpr size_t maxDocument = 1536 * 1024;
// A reading view for pages whose layout depends on a canvas or JS.
// This styles the DOM from the network, including real text, URLs and ids.
constexpr auto readingStyle = R"CSS(
html {background:#f3f6ff;color:#172744;}
body {margin:0 auto;max-width:860px;padding:26px 34px 56px;font-size:17px;line-height:1.48;}
main,header,nav,article,section,aside,footer,figure,figcaption {display:block}
canvas,svg,iframe,script,template,style,[hidden],.skip-link,.menu-toggle,button[aria-hidden=true] {display:none}
a {color:#135ed7;text-decoration:underline;}
img {max-width:100%;height:auto;border-radius:12px}
pre,code {font-family:monospace;background:#e4edfb;white-space:pre-wrap;}
h1 {font-size:36px;line-height:1.2;margin:18px 0;}
h2 {font-size:26px;margin:24px 0 12px;}
p {margin:12px 0;}
header,header nav,header ul {display:flex;align-items:center;gap:16px;flex-wrap:wrap;}
header {justify-content:space-between;padding:12px 0;}
header li,nav li {display:inline;margin-right:10px}
header ul,nav ul {padding:0;margin:0;list-style:none;}
header a,nav a {font-size:15px;font-weight:600;text-decoration:none}
header > a:first-child {font-size:19px;color:#15263d;font-weight:bold;}
section.hero {padding:24px 20px;border-radius:22px;background:#2350c2;
              background-image:linear-gradient(#2d78f7,#253caa);color:white;text-align:center;margin:16px 0 24px;}
.hero h1 {margin:4px 0 12px;font-size:35px;}
.hero button {display:inline;background:transparent;border:0;font-size:inherit;color:inherit;}
.hero p span {display:block;margin:6px;}
.hero p span:first-child {font-size:24px;font-weight:bold;}
.hero a {color:white;}
.showcase {display:flex;flex-wrap:wrap;gap:12px;}
.showcase > a {display:block;flex:1 1 170px;background:#fff;border:1px solid #d5dfee;
               padding:16px;border-radius:16px;text-decoration:none;}
.showcase small,.showcase strong {display:block;}
.showcase small {font-size:13px;color:#536480;margin-bottom:10px;}
.showcase strong {font-size:20px;}
footer {margin-top:30px;color:#586782;font-size:14px;}
)CSS";
bool supported(const string& url)
{
    auto parsed = web::parseUrl(url);
    return parsed.valid && (parsed.scheme == "http" || parsed.scheme == "https") && !parsed.host.empty();
}
}
bool sameOrigin(const string& a, const string& b)
{
    http::Url x, y;
    return http::Url::parse(a, &x) && http::Url::parse(b, &y) && x.scheme == y.scheme && x.host == y.host &&
           x.effectivePort() == y.effectivePort();
}
string Page::resolve(std::string_view ref) const
{
    string result = web::resolveUrl(baseUrl, ref);
    if (supported(result)) return result;
    if (!localRoot.empty() && !ref.empty()) {
        if (ref.front() == '#') return web::urlWithoutFragment(url) + string(ref);
        auto path = localFile(result, Asset::Document);
        if (!path.empty()) {
            auto hash = result.find('#');
            if (hash != string::npos) path += result.substr(hash);
            return path;
        }
    }
    return {};
}
string Page::link(web::Node* n) const
{
    if (!n) return {};
    auto* el = n->isElement() ? n->asElement() : n->parentElement();
    Element* a = el ? el->closest(web::T_a) : nullptr;
    if (!a || !a->hasAttr("href")) return {};
    auto href = a->attrValue("href");
    // A root-relative link out of a bundled website points to its public
    // host. Resolve it only on the link path, never for script data access.
    constexpr std::string_view sites = "/Library/Websites/";
    if (base::startsWith(localRoot, sites) && base::startsWith(href, "/") && !base::startsWith(href, "//")) {
        auto host = localRoot.substr(sites.size());
        host.resize(host.find('/'));
        if (host.find('.') != string::npos && host.find_first_of(":@?#") == string::npos)
            return web::resolveUrl("https://" + host + "/", href);
    }
    return resolve(href);
}
bool Page::fetch(const string& ref, http::Response& r, size_t limit, int timeout)
{
    if (cancel.load() || !supported(ref)) return false;
    http::Request req;
    req.url = web::urlWithoutFragment(ref);
    req.headers = {{"User-Agent", "Mozilla/5.0 (MiniOS; x86) Ripple/1.0"},
                   {"Accept", "text/html, text/css, image/png, image/jpeg, */*;q=0.5"}};
    req.timeoutMs = std::min(timeout, 12000);
    req.totalMs = timeout;
    req.maxBody = limit;
    if (limit != maxDocument) req.maxRedirects = 0;
    req.onProgress = [this](uint64_t, uint64_t) { return !cancel.load(); };
    r = http::fetch(req);
    return r.error.empty() && r.status != 0;
}
void Page::load(const string& request)
{
    url = baseUrl = request;
    if (!request.empty() && request[0] == '/') {
        string body;
        char resolved[PATH_MAX];
        auto path = request.substr(0, request.find_first_of("?#"));
        if (!realpath(path.c_str(), resolved) || !base::readFile(resolved, &body, maxDocument)) {
            error = "Не вдалося прочитати файл";
            return;
        }
        localRoot = base::pathParent(resolved);
        if (localRoot != "/") localRoot += "/";
        baseUrl = "file://" + string(resolved);
        decode(std::move(body), "text/html");
        return;
    }
    http::Response response;
    if (!fetch(request, response, maxDocument, 22000)) {
        error = response.error.empty() ? "Введіть адресу HTTP або HTTPS." : response.error;
        return;
    }
    url = baseUrl = web::urlWithoutFragment(response.url);
    auto hash = request.find('#');
    if (hash != string::npos) url += request.substr(hash);
    applyPolicy(response.header("content-security-policy"));
    status = response.status;
    secure = response.secure;
    string type = response.contentType();
    if (response.ok()) source = response.body;
    if (type == "text/plain" || type == "application/json") {
        string escaped = base::replaceAll(base::replaceAll(response.body, "&", "&amp;"), "<", "&lt;");
        response.body = "<html><body><pre style='white-space:pre-wrap'>" + escaped + "</pre></body></html>";
    } else if (!type.empty() && type != "text/html" && type != "application/xhtml+xml") {
        error = "Непідтримуваний формат  " + type;
        return;
    }
    if (response.body.empty()) {
        error = "HTTP " + std::to_string(status) + "  " + response.reason;
        return;
    }
    decode(std::move(response.body), response.header("content-type"));
}
void Page::decode(string body, const string& type)
{
    documentUrl = web::urlWithoutFragment(url);
    http::Url site;
    if (!localRoot.empty())
        storageKey = baseUrl;
    else if (http::Url::parse(documentUrl, &site))
        storageKey = site.scheme + "://" + site.host + ":" + std::to_string(site.effectivePort());
    web::Encoding enc;
    size_t bom = web::sniffBom(body, &enc);
    if (!bom && !web::encodingFromContentType(type, &enc) && !web::prescanMeta(body, &enc))
        enc = web::guessEncoding(body);
    if (std::count(body.begin(), body.end(), '<') > 48000) {
        error = "Ця сторінка завелика для MiniOS.";
        return;
    }
    web::parseHtml(&doc, web::decodeAll(std::string_view(body).substr(bom), enc));
    if (doc.nodeCount > 32000) {
        error = "Забагато елементів для відображення.";
        return;
    }
    bool canvas = false;
    for (auto* n = doc.firstChild; n; n = n->nextInOrder())
        if (auto* e = n->asElement()) {
            if (e->is(web::T_title) && title.empty()) title = base::trim(e->textContent());
            if (e->is(web::T_base) && baseUrl == web::urlWithoutFragment(url) && e->hasAttr("href")) {
                string other = resolve(e->attrValue("href"));
                if (!other.empty()) baseUrl = other;
            }
            if (e->is(web::T_meta) && base::lower(e->attrValue("http-equiv")) == "content-security-policy")
                applyPolicy(string(e->attrValue("content")));
            for (const auto& a : e->attrs)
                if (base::startsWith(*a.name, "on") && a.name->size() > 2) scripted = true;
            if (e->is(web::T_script)) {
                scripted = true;
                if (base::contains(e->attrValue("src"), "three.")) canvas = true;
            }
        }
    if (title.empty()) title = web::parseUrl(url).host;
    if (title.empty()) title = base::pathName(url);
    setTitle(std::move(title));
    titleChanged = false;
    loadAssets();
    reader = canvas && scripted && styles.empty();
    if (scripted && allowJS && !cancel.load()) loadScripts();
}
void Page::setTitle(string text)
{
    title = std::move(text);
    titleChanged = true;
    if (title.size() > 160) {
        title.resize(160);
        while (!title.empty() && !base::utf8Valid(title))
            title.pop_back();
    }
}
void Page::loadAssets()
{
    int sheets = 0, images = 0;
    size_t bytes = 0;
    uint64_t pixels = 0;
    // Never convert a page URL into a local file access. Subresources stay
    // on the document origin, and there is a shared budget per navigation.
    time_t start = time(nullptr);
    for (auto* n = doc.firstChild; n && !cancel.load(); n = n->nextInOrder()) {
        auto* e = n->asElement();
        if (!e) continue;
        if (e->is(web::T_style) && styles.size() < 60) styles.push_back({baseUrl, {}, e});
        if (time(nullptr) - start >= 10) continue;
        if (e->is(web::T_link) && e->attrValue("rel") == "stylesheet" && sheets < 6 && bytes < 1024 * 1024) {
            auto src = web::resolveUrl(baseUrl, e->attrValue("href"));
            if (src.empty() || !permittedAsset(src)) continue;
            sheets++;
            string sheet;
            if (readAsset(src, Asset::Style, sheet, 384 * 1024, 4200)) {
                bytes += sheet.size();
                styles.push_back({src, std::move(sheet), e});
            }
        }
        if (!e->is(web::T_img) || images >= 10 || bytes > 3500000 || !e->hasAttr("src")) continue;
        string src(e->attrValue("src"));
        string data;
        if (base::startsWith(src, "data:image/")) {
            string mime;
            if (!web::decodeDataUrl(src, &mime, &data)) continue;
        } else {
            auto target = web::resolveUrl(baseUrl, src);
            if (target.empty() || !permittedAsset(target) || resources.count(src)) continue;
            images++;
            if (!readAsset(target, Asset::Image, data, 1024 * 1024, 3800)) continue;
        }
        int w, h;
        const char* format = nullptr;
        bytes += data.size();
        if (!gfx_image_info(data.data(), data.size(), &w, &h, &format) || w < 1 || h < 1 ||
            uint64_t(w) * h + pixels > 4000000)
            continue;
        pixels += uint64_t(w) * h;
        resources[src].pixels = mk::Image::decode(data.data(), data.size());
    }
}
web::ImageResource* Page::imageFor(Element* e)
{
    auto i = resources.find(string(e->attrValue("src")));
    return i == resources.end() ? nullptr : &i->second;
}
bool Page::imageSize(web::ImageResource* r, float* w, float* h)
{
    if (!r || !r->pixels) return false;
    *w = r->pixels.width();
    *h = r->pixels.height();
    return true;
}
string Page::controlLabel(Element* el)
{
    if (base::lower(el->attrValue("type")) == "password") return "••••••";
    if (values.count(el)) return values[el];
    if (el->hasAttr("value")) return string(el->attrValue("value"));
    if (el->is(web::T_button)) return el->textContent();
    if (el->attrValue("type") == "submit") return "Надіслати";
    return string(el->attrValue("placeholder"));
}
string Page::submit(Element* el)
{
    auto* form = el->closest(web::T_form);
    if (!form) return "";
    auto method = base::lower(base::trim(form->attrValue("method")));
    if (!method.empty() && method != "get") return "";
    string action = resolve(form->attrValue("action"));
    if (action.empty()) return "";
    auto q = action.find_first_of("?#");
    if (q != string::npos) action.resize(q);
    string sep = "?";
    for (auto* n = form->firstChild; n; n = n->nextInOrder(form))
        if (auto* input = n->asElement()) {
            if (!input->is(web::T_input) || !input->hasAttr("name") || input->hasAttr("disabled")) continue;
            auto type = base::lower(input->attrValue("type"));
            if ((type == "checkbox" || type == "radio") && !input->hasAttr("checked")) continue;
            if (type == "reset" || type == "button") continue;
            if (type == "password" || type == "file") return "";
            if (type == "submit" && input != el) continue;
            string value = values.count(input) ? values[input] : string(input->attrValue("value"));
            action += sep + web::formUrlEncode(input->attrValue("name")) + "=" + web::formUrlEncode(value);
            sep = "&";
        }
    return action;
}
void Page::layout(float w, float h, bool force)
{
    force = force || dirty;
    if (!error.empty() || w < 32 || h < 16 || (!force && width == w && height == h && tree)) return;
    width = w;
    height = h;
    tree.reset();
    hitsDirty = true;
    // Reset boxes, parsed inline styles and calc handles. Author sheets
    // below can be shared independently across layout generations.
    for (auto* n = doc.firstChild; n; n = n->nextInOrder())
        if (auto* e = n->asElement()) e->extra.reset();
    if (dirty) {
        // Pointer up can arrive between layout and paint. Keep the hit
        // regions of the last presented frame until paint replaces them.
        vectors.clear();
        dirty = false;
    }
    // Keep parsed author and user-agent rules across text changes. Check
    // the ordered sources, including dynamically edited or disabled styles.
    vector<AppliedSheet> sources;
    if (reader)
        sources.push_back({nullptr, readingStyle});
    else {
        for (auto* n = doc.firstChild; n && sources.size() < 60; n = n->nextInOrder()) {
            auto* e = n->asElement();
            if (!e || e->hasAttr("disabled")) continue;
            if (e->is(web::T_style)) {
                sources.push_back({nullptr, e->textContent()});
            } else if (e->is(web::T_link)) {
                for (const auto& sheet : styles)
                    if (sheet.owner == e && sheet.url == web::resolveUrl(baseUrl, e->attrValue("href"))) {
                        sources.push_back({&sheet, {}});
                        break;
                    }
            }
        }
    }
    if (!css) {
        css = std::make_unique<web::StyleEngine>(&doc);
        css->setBaseUrl(baseUrl);
    }
    css->setEnvironment(environment());
    if (sources != appliedStyles) {
        css->clearSheets();
        appliedStyles = std::move(sources);
        for (const auto& sheet : appliedStyles) {
            const auto* ext = sheet.external;
            css->addSheet(web::parseStylesheet(ext ? ext->content : sheet.embedded,
                                               css->parseContext(ext ? ext->url : baseUrl)));
        }
    }
    css->rebuild();
    css->resolveAll();
    tree = std::make_unique<web::LayoutTree>(css.get(), this);
    tree->build();
    tree->layout(w, h);
    needed.clear();
    if (!reader) collect(tree->root());
    extent = std::clamp(tree->documentHeight(), h, 1000000.f);
    search(find);
}
void Page::collect(Box* b)
{
    if (!b || needed.size() + backgrounds.size() >= 8) return;
    if (b->style && b->style->background) {
        for (const auto& item : b->style->background->value.images) {
            if (item.kind != web::BgImage::Url || !permittedAsset(item.url) || backgrounds.count(item.url))
                continue;
            if (std::find(needed.begin(), needed.end(), item.url) == needed.end()) needed.push_back(item.url);
        }
    }
    for (auto* ch = b->firstChild; ch; ch = ch->next)
        collect(ch);
}
void Page::loadBackground(const string& source, mk::Image& image)
{
    string data;
    if (!readAsset(source, Asset::Image, data, 1024 * 1024, 5400)) return;
    int w, h;
    const char* format = nullptr;
    if (gfx_image_info(data.data(), data.size(), &w, &h, &format) && w > 0 && h > 0 &&
        uint64_t(w) * h <= 1440000)
        image = mk::Image::decode(data.data(), data.size());
}
float Page::anchor(const string& fragment)
{
    if (!tree || fragment.empty()) return 0;
    Element* target = doc.getElementById(fragment);
    if (!target)
        for (auto* n = doc.firstChild; n; n = n->nextInOrder()) {
            if (auto* e = n->asElement(); e && e->is(web::T_a) && e->attrValue("name") == fragment) {
                target = e;
                break;
            }
        }
    float x, y, w, h;
    if (target && tree->elementRect(target, &x, &y, &w, &h)) return std::max(0.f, y - 8);
    return 0;
}
void Page::search(string query)
{
    find = std::move(query);
    found.clear();
    if (find.empty() || !tree) return;
    for (auto* n = doc.firstChild; n; n = n->nextInOrder())
        if (n->isText() && base::matches(static_cast<web::Text*>(n)->data, find)) {
            float x, y, w, h;
            if (n->parentElement() && tree->elementRect(n->parentElement(), &x, &y, &w, &h)) found.push_back(y);
        }
}
}
