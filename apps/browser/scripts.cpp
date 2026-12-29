// Navigation-time subresources and data requests have different lifetimes.
// Only original local HTML can load neighboring JS files. The script bridge
// always uses HTTP and never accepts a filename.
#include "page.h"
#include <cstdlib>
#include <limits.h>

namespace ripple
{
namespace
{
bool jsMime(const string& type)
{
    return type == "application/javascript" || type == "text/javascript" ||
           type == "application/ecmascript" || type == "text/ecmascript" ||
           type == "application/x-javascript" || type == "text/jscript";
}
}

// A local document may use static assets from its own directory. Resolve
// symlinks before checking the boundary, and check the final file extension.
// No network document, fetch(), or XMLHttpRequest can enter this path.
string Page::localFile(const string& address, Asset kind) const
{
    if (localRoot.empty() || address.size() >= PATH_MAX) return {};
    auto uri = web::parseUrl(address);
    if (uri.scheme != "file" || !uri.host.empty() || !uri.userinfo.empty() || !uri.port.empty()) return {};
    string path = web::percentDecode(uri.path);
    if (path.empty() || path[0] != '/' || path.find('\0') != string::npos || path.find('\\') != string::npos)
        return {};
    if (kind == Asset::Document && path.back() == '/') path += "index.html";
    char resolved[PATH_MAX];
    if (!realpath(path.c_str(), resolved) || !base::startsWith(resolved, localRoot)) return {};
    const auto ext = base::pathExtension(resolved);
    if (kind == Asset::Script && (ext == "js" || ext == "mjs")) return resolved;
    if (kind == Asset::Style && ext == "css") return resolved;
    if (kind == Asset::Document && (ext == "html" || ext == "htm")) return resolved;
    if (kind == Asset::Image && (ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "bmp" ||
                                  ext == "gif" || ext == "qoi"))
        return resolved;
    return {};
}

bool Page::permittedAsset(const string& address) const
{
    if (!localRoot.empty()) return base::startsWith(address, "file:///");
    return sameOrigin(documentUrl, address);
}

bool Page::readAsset(const string& address, Asset kind, string& out, size_t limit, int timeout)
{
    if (cancel.load() || !permittedAsset(address)) return false;
    if (!localRoot.empty()) {
        string path = localFile(address, kind);
        return !path.empty() && base::readFile(path, &out, limit);
    }
    http::Response response;
    if (!fetch(address, response, limit, timeout) || !response.ok() || !sameOrigin(address, response.url)) return false;
    if (kind == Asset::Style && response.contentType() != "text/css") return false;
    if (kind == Asset::Script && !jsMime(response.contentType())) return false;
    out = std::move(response.body);
    return true;
}

void Page::message(string text, bool failure)
{
    if (failure) failures++;
    if (text.size() > 420) {
        text.resize(420);
        while (!text.empty() && !base::utf8Valid(text))
            text.pop_back();
        text += "…";
    }
    if (console.size() == 32) console.erase(console.begin());
    console.push_back(std::move(text));
    repaint = true;
}

// Intersect header and meta policies. Only self, wildcard and scheme sources
// within the document origin are eligible. Unimplemented nonces/hashes do
// not grant permission to run inline code.
void Page::applyPolicy(const string& content)
{
    for (const auto& policy : base::split(base::lower(content), ',')) {
        std::map<string, string> rules;
        for (const auto& part : base::split(policy, ';')) {
            auto tokens = web::splitSpace(part);
            if (tokens.empty()) continue;
            string key(tokens.front());
            if (rules.count(key)) continue;
            auto& rule = rules[key];
            rule = " ";
            for (size_t i = 1; i < tokens.size(); ++i)
                rule += string(tokens[i]) + " ";
        }
        if (rules.count("sandbox") && !base::contains(rules["sandbox"], " allow-scripts ")) allowJS = false;
        auto rule = [&](string key, bool script) {
            if (rules.count(key)) return rules[key];
            if (script && rules.count("script-src")) return rules["script-src"];
            return rules.count("default-src") ? rules["default-src"] : string();
        };
        auto self = [&](const string& value) {
            if (value.empty()) return true;
            if (base::contains(value, " 'strict-dynamic' ")) return false;
            return base::contains(value, " 'self' ") || base::contains(value, " * ") ||
                   base::contains(value, " " + web::parseUrl(url).scheme + ": ");
        };
        auto unsafe = [](const string& value) {
            return value.empty() || (base::contains(value, " 'unsafe-inline' ") && !base::contains(value, "'nonce-") &&
                                     !base::contains(value, "'sha") && !base::contains(value, "'strict-dynamic'"));
        };
        auto elements = rule("script-src-elem", true);
        auto scripts = rule("script-src", true);
        allowInline &= unsafe(elements);
        allowHandlers &= unsafe(rule("script-src-attr", true));
        allowExternal &= self(elements);
        allowEval &= scripts.empty() || base::contains(scripts, " 'unsafe-eval' ");
        allowConnect &= self(rule("connect-src", false));
    }
}

void Page::loadScripts()
{
    vector<ScriptSource> sources, deferred;
    size_t remaining = 3u << 20;
    uint64_t until = base::nowMs() + 12500;
    int attempts = 0;
    for (auto* n = doc.firstChild; n && !cancel.load(); n = n->nextInOrder()) {
        auto* e = n->asElement();
        if (!e || !e->is(web::T_script) || e->closest(web::T_template)) continue;
        auto type = base::lower(base::trim(e->attrValue("type")));
        bool module = type == "module";
        if (!type.empty() && !module && !jsMime(type)) continue;
        if (e->hasAttr("nomodule") && !module) continue;
        string src = base::trim(e->attrValue("src"));
        string name = "inline", code;
        if (sources.size() + deferred.size() >= 48 || !remaining) {
            message("JavaScript size limit", true);
            break;
        }
        if (e->hasAttr("src")) {
            if (src.empty() || !allowExternal || e->hasAttr("integrity")) {
                message("Blocked script: " + src, true);
                continue;
            }
            if (++attempts > 16 || base::nowMs() >= until) {
                message("Script request limit: " + src, true);
                continue;
            }
            size_t limit = std::min<size_t>(remaining, 1280u * 1024);
            name = web::resolveUrl(baseUrl, src);
            if (name.empty() || !readAsset(name, Asset::Script, code, limit, 5200)) {
                message("Cannot load script: " + src, true);
                continue;
            }
        } else {
            if (!allowInline) {
                message("Content policy blocked inline script", true);
                continue;
            }
            code = e->textContent();
        }
        if (code.empty() || code.size() > remaining) continue;
        remaining -= code.size();
        auto& list = module || (!src.empty() && e->hasAttr("defer")) ? deferred : sources;
        list.push_back({e, name, std::move(code), module});
    }
    for (auto& item : deferred)
        sources.push_back(std::move(item));
    if (!cancel.load()) startScripts(sources);
}

bool Page::queueRequest(const string& ref, int id)
{
    if (!localRoot.empty() || !allowConnect || requests.size() + inFlight >= 8 ||
        ref.size() > 4096 || cancel.load()) return false;
    auto target = resolve(ref);
    if (target.empty() || !sameOrigin(url, target)) return false;
    requests.push_back({target, id});
    return true;
}

int Page::requestData(const string& ref, string& body)
{
    http::Response response;
    if (!fetch(ref, response, 1u << 20, 8000) || !sameOrigin(ref, response.url) ||
        (response.status >= 300 && response.status < 400))
        return 0;
    body = std::move(response.body);
    return response.status;
}
}
