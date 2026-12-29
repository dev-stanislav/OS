// QuickJS runs on the loader until the document is committed, then exclusively
// on the UI thread. Page changes discard the entire VM, including queued jobs.
#include "canvas.h"
#include "webgl.h"
#include <time.h>
#include <set>

namespace ripple
{
using web::Node;
namespace
{
JSValue toJS(JSContext* ctx, std::string_view text)
{
    return JS_NewStringLen(ctx, text.empty() ? "" : text.data(), text.size());
}
string fromJS(JSContext* ctx, JSValueConst value, size_t limit = 256u << 10)
{
    size_t size = 0;
    const char* str = JS_ToCStringLen(ctx, &size, value);
    if (!str) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return {};
    }
    string text(str, std::min(size, limit));
    JS_FreeCString(ctx, str);
    return text;
}
int number(JSContext* ctx, JSValueConst v)
{
    int32_t i = 0;
    if (JS_IsNumber(v)) JS_ToInt32(ctx, &i, v);
    return i;
}
bool validName(const string& name)
{
    if (name.empty() || name.size() > 160) return false;
    for (unsigned char c : name)
        if (c <= 32 || c == '/' || c == '>' || c == '<' || c == '=' || c == '"' || c == '\'') return false;
    return true;
}
}

struct Script {
    Page& page;
    web::Document& doc;
    JSRuntime* runtime = nullptr;
    JSContext* ctx = nullptr;
    JSValue deliver = JS_UNDEFINED;
    uint64_t cutoff = 0, cpuLimit = 0, started = 0;
    bool interrupted = false;
    size_t writeBudget = 8u << 20;
    unsigned calls = 0;
    unsigned warmup = 2;
    std::map<Node*, int> handles;
    vector<Node*> nodes{nullptr};
    std::set<Node*> detached;
    explicit Script(Page& p) : page(p), doc(p.doc) { handle(&doc); }
    ~Script()
    {
        if (runtime) JS_UpdateStackTop(runtime);
        if (ctx) {
            JS_FreeValue(ctx, deliver);
            JS_FreeContext(ctx);
        }
        if (runtime) JS_FreeRuntime(runtime);
        for (Node* node : detached)
            web::destroyTree(node);
    }
    int handle(Node* node)
    {
        if (!node) return 0;
        int& id = handles[node];
        if (!id) {
            id = int(nodes.size());
            nodes.push_back(node);
        }
        return id;
    }
    Node* lookup(int id) { return id > 0 && size_t(id) < nodes.size() ? nodes[id] : nullptr; }
    JSValue id(Node* node) { return JS_NewInt32(ctx, handle(node)); }
    void detach(Node* node)
    {
        if (!node || node == &doc) return;
        if (page.focused && node->contains(page.focused)) page.focused = nullptr;
        node->remove();
        detached.insert(node);
        page.dirty = true;
    }
    void clear(Node* node)
    {
        while (node->firstChild)
            detach(node->firstChild);
    }
    bool attach(Element* parent, Node* child, Node* before)
    {
        if (!parent || !child || child == &doc || child->contains(parent) || (before && before->parent != parent))
            return false;
        if (child == before) return true;
        unsigned level = 1;
        for (Node* p = parent->parent; p; p = p->parent)
            level++;
        if (level > web::kMaxTreeDepth) return false;
        child->depth = uint16_t(level);
        for (auto* n = child->firstChild; n; n = n->nextInOrder(child)) {
            n->depth = n->parent->depth + 1;
            if (n->depth > web::kMaxTreeDepth) return false;
        }
        detached.erase(child);
        parent->insertBefore(child, before);
        page.dirty = true;
        return true;
    }
    // Fragment parsing gets its own atom table. Re-intern every tag and
    // attribute in the destination and keep existing JS node references valid.
    void fragment(Element* el, const string& source, Node* before)
    {
        web::Document temp;
        web::parseHtml(&temp, "<body>" + source);
        Node* body = temp.body();
        if (!body || temp.nodeCount + doc.nodeCount > 32768) return;
        Node* parent = el;
        for (Node* n = body->firstChild; n && doc.nodeCount < 32768;) {
            Node* copy = nullptr;
            if (auto* child = n->asElement()) {
                auto* e = doc.createElement(*child->name, child->ns);
                for (const auto& a : child->attrs)
                    e->setAttr(*a.name, a.value);
                copy = e;
            } else if (n->isText())
                copy = doc.createText(static_cast<web::Text*>(n)->data);
            if (copy) parent->insertBefore(copy, parent == el ? before : nullptr);
            if (copy && n->firstChild && copy->depth < web::kMaxTreeDepth) {
                parent = copy;
                n = n->firstChild;
                continue;
            }
            while (n && !n->next && n->parent != body) {
                n = n->parent;
                parent = parent->parent;
            }
            n = n ? n->next : nullptr;
        }
        page.dirty = true;
    }
    JSValue select(Node* node, const string& selector, const string& op)
    {
        if (selector.empty() || selector.size() > 2048)
            return JS_ThrowSyntaxError(ctx, "empty or oversized selector");
        auto tokens = web::tokenizeCss(selector);
        vector<web::Selector> selectors;
        if (!web::parseSelectorList(tokens.data(), tokens.data() + tokens.size(), doc.atoms, &selectors))
            return JS_ThrowSyntaxError(ctx, "invalid CSS selector");
        JSValue list = op == "all" ? JS_NewArray(ctx) : JS_UNDEFINED;
        uint32_t count = 0;
        web::MatchContext scope;
        scope.scope = node->asElement();
        for (Node* n = op == "matches" ? node : node->firstChild; n; n = n->nextInOrder(node)) {
            if (auto* el = n->asElement())
                for (const auto& sel : selectors) {
                    scope.steps = 0;
                    if (!web::matchesSelector(sel, el, scope)) continue;
                    if (op == "matches") return JS_TRUE;
                    if (op == "one") return id(n);
                    if (JS_SetPropertyUint32(ctx, list, count++, id(n)) < 0) {
                        JS_FreeValue(ctx, list);
                        return JS_EXCEPTION;
                    }
                    break;
                }
            if (op == "matches") return JS_FALSE;
        }
        return op == "all" ? list : id(nullptr);
    }
    bool spend(size_t size)
    {
        if (doc.nodeCount >= 32768 || size > writeBudget) return false;
        writeBudget -= size;
        return true;
    }
    static JSValue native(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
    {
        auto* s = static_cast<Script*>(JS_GetContextOpaque(ctx));
        if (!s || argc == 0 || !JS_IsString(argv[0])) return JS_UNDEFINED;
        if (++s->calls > 50000 || ((s->calls & 63) == 0 && interrupt(s->runtime, s)))
            return JS_ThrowRangeError(ctx, "DOM work limit");
        auto arg = [&](int i) { return i < argc ? argv[i] : JS_UNDEFINED; };
        auto op = fromJS(ctx, argv[0], 48);
        auto* node = s->lookup(number(ctx, arg(1)));
        if (op == "gl" && argc >= 3 && node && JS_IsString(argv[2]))
            return webGLCommand(s->page, ctx, node->asElement(), fromJS(ctx, argv[2], 16), arg(3), arg(4));
        if (op == "2d" && argc >= 4 && node && JS_IsString(argv[2])) {
            auto* src = s->lookup(number(ctx, argv[3]));
            return canvasCommand(s->page, ctx, node->asElement(), src ? src->asElement() : nullptr,
                                 fromJS(ctx, argv[2], 32), argc - 4, argv + 4);
        }
        return s->bridge(op, node, arg(2), arg(3), arg(4));
    }
    JSValue bridge(const string& op, Node* n, JSValueConst a, JSValueConst b, JSValueConst c)
    {
        auto str = [&](JSValueConst v) { return JS_IsString(v) ? fromJS(ctx, v) : string(); };
        auto num = [&](int value) { return JS_NewInt32(ctx, value); };
        auto limit = [&] { return JS_ThrowRangeError(ctx, "document capacity exceeded"); };
        if (op == "now") return JS_NewFloat64(ctx, double(base::nowMs() - started));
        if (op == "base") return toJS(ctx, page.baseUrl);
        if (op == "url") return toJS(ctx, page.url);
        if (op == "media") {
            string query = str(a);
            if (query.size() > 2048) return JS_FALSE;
            return JS_NewBool(ctx, web::mediaMatches(web::parseMediaList(query), page.environment()));
        }
        if (op == "width") return num(int(page.width));
        if (op == "height") return num(int(page.height));
        if (op == "top") return num(int(page.viewTop));
        if (op == "extent") return num(int(page.extent));
        if (op == "resolve") return toJS(ctx, web::resolveUrl(str(b), str(a)));
        if (op == "local" || op == "session") {
            auto storage = op == "local" ? page.local : page.session;
            if (!storage || page.storageKey.empty()) return JS_ThrowTypeError(ctx, "Storage unavailable");
            auto result = storage->access(page.storageKey, str(a), str(b), str(c));
            if (result.isString()) return toJS(ctx, result.asString());
            if (result.type() == base::Json::Bool) return JS_NewBool(ctx, result.asBool());
            if (result.type() == base::Json::Number) return num(int(result.asInt()));
            return JS_NULL;
        }
        if (op == "fetch") return JS_NewBool(ctx, page.queueRequest(str(a), number(ctx, b)));
        if (op == "log") {
            page.message(str(a), number(ctx, b) == 1);
            return JS_UNDEFINED;
        }
        if (op == "wake") {
            uint64_t now = base::nowMs();
            int delay = number(ctx, a), frame = number(ctx, b);
            page.wake = delay < 0 ? 0 : now + unsigned(delay);
            page.frameWake = frame < 0 ? 0 : now + unsigned(frame);
            return JS_UNDEFINED;
        }
        if (op == "alert") {
            if (page.alert.empty()) page.alert = str(a).substr(0, 540);
            return JS_UNDEFINED;
        }
        if (op == "go") {
            auto ref = str(a);
            auto url = page.resolve(ref);
            bool same = !page.localRoot.empty() ? base::startsWith(ref, "#") : sameOrigin(page.url, url);
            if (!url.empty() && url.size() <= 4096 && same) page.navigation = url;
            return JS_UNDEFINED;
        }
        if (op == "scroll") {
            page.scrollRequest = std::max(0, number(ctx, a));
            return JS_UNDEFINED;
        }
        if (op == "active") return id(page.focused ? page.focused : doc.body());
        if (op == "root") return id(doc.documentElement());
        if (op == "body") return id(doc.body());
        if (op == "head") return id(doc.head());
        if (op == "byId") return id(doc.getElementById(str(a)));
        if (op == "title") return toJS(ctx, page.title);
        if (op == "setTitle") {
            page.setTitle(str(a));
            return JS_UNDEFINED;
        }
        if (op == "create" || op == "createText") {
            auto text = str(a);
            if (!spend(text.size() + 96)) return limit();
            Node* node;
            if (op == "create") {
                if (!validName(text)) return JS_ThrowTypeError(ctx, "invalid tag");
                node = doc.createElement(base::lower(text), number(ctx, b) == 1 ? web::NS_SVG : web::NS_HTML);
            } else
                node = doc.createText(text);
            detached.insert(node);
            return id(node);
        }
        if (!n) return JS_UNDEFINED;
        auto* e = n->asElement();
        if (op == "type") return num(n == &doc ? 9 : e ? 1 : n->isText() ? 3 : n->type == web::NodeType::Comment ? 8 : 10);
        if (op == "parent") return id(n->parent);
        if (op == "first") return id(n->firstChild);
        if (op == "last") return id(n->lastChild);
        if (op == "prev") return id(n->prev);
        if (op == "next") return id(n->next);
        if (op == "contains") return JS_NewBool(ctx, n->contains(lookup(number(ctx, a))));
        if (op == "children" || op == "childNodes") {
            auto list = JS_NewArray(ctx);
            int i = 0;
            for (auto* child = n->firstChild; child; child = child->next)
                if (op == "childNodes" || child->isElement()) {
                    if (JS_SetPropertyUint32(ctx, list, i++, id(child)) < 0) {
                        JS_FreeValue(ctx, list);
                        return JS_EXCEPTION;
                    }
                }
            return list;
        }
        if (op == "one" || op == "all" || op == "matches") return select(n, str(a), op);
        if (op == "text") return toJS(ctx, n->textContent());
        if (op == "html" || op == "outer") return toJS(ctx, web::serialize(n, op == "outer"));
        if (op == "remove") {
            if (n->parent && n->parent != &doc) detach(n);
            return JS_UNDEFINED;
        }
        if (op == "setText" && (n->isText() || e)) {
            auto value = str(a);
            if (!spend(value.size() + 8)) return limit();
            if (n->isText())
                static_cast<web::Text*>(n)->data = value;
            else if (n->firstChild && !n->firstChild->next && n->firstChild->isText() && !value.empty())
                static_cast<web::Text*>(n->firstChild)->data = value;
            else {
                clear(n);
                if (!value.empty()) n->appendChild(doc.createText(value));
            }
            page.dirty = true;
            return JS_UNDEFINED;
        }
        if (!e) return JS_UNDEFINED;
        if (op == "insert") {
            if (!attach(e, lookup(number(ctx, a)), lookup(number(ctx, b))))
                return JS_ThrowTypeError(ctx, "invalid child or ancestor");
            return JS_UNDEFINED;
        }
        if (op == "markup") {
            auto source = str(a);
            if (!spend(source.size() + 64)) return limit();
            auto* before = lookup(number(ctx, b));
            if (before && before->parent != e) return JS_ThrowTypeError(ctx, "invalid reference node");
            if (number(ctx, c)) {
                clear(e);
                before = nullptr;
            }
            if (!source.empty()) fragment(e, source, before);
            return JS_UNDEFINED;
        }
        if (op == "tag") return toJS(ctx, *e->name);
        if (op == "attr") {
            auto* value = e->attr(str(a));
            return value ? toJS(ctx, *value) : JS_NULL;
        }
        if (op == "attrs") {
            auto list = JS_NewArray(ctx);
            for (size_t i = 0; i < e->attrs.size(); ++i)
                if (JS_SetPropertyUint32(ctx, list, i, toJS(ctx, *e->attrs[i].name)) < 0) {
                    JS_FreeValue(ctx, list);
                    return JS_EXCEPTION;
                }
            return list;
        }
        if (op == "set" || op == "unset") {
            auto key = str(a);
            if (!validName(key)) return JS_ThrowTypeError(ctx, "invalid attribute");
            auto value = str(b);
            if (e->is(web::T_canvas) && (key == "width" || key == "height")) {
                page.canvases.erase(e);
                page.repaint = true;
            }
            if (op == "set" && (!e->hasAttr(key) || e->attrValue(key) != value)) {
                if (!spend(key.size() + value.size() + 8)) return limit();
                e->setAttr(key, value);
            } else if (op == "unset" && e->hasAttr(key)) {
                e->removeAttr(key);
            } else
                return JS_UNDEFINED;
            if (!page.dirty && key == "style" && page.tree && page.css && page.css->refreshPaintAttribute(e))
                page.hitsDirty = page.repaint = true;
            else
                page.dirty = true;
            return JS_UNDEFINED;
        }
        if (op == "value") {
            auto it = page.values.find(e);
            if (it != page.values.end()) return toJS(ctx, it->second);
            return e->is(web::T_textarea) ? toJS(ctx, e->textContent()) : toJS(ctx, e->attrValue("value"));
        }
        if (op == "setValue") {
            auto value = str(a);
            if (!spend(value.size())) return limit();
            page.values[e] = std::move(value);
            page.repaint = true;
            return JS_UNDEFINED;
        }
        if (op == "focus") {
            page.focused = number(ctx, a) ? e : nullptr;
            return JS_UNDEFINED;
        }
        if (op == "rect") {
            if (!page.tree) page.measurePending = true;
            float x = 0, y = 0, w = 0, h = 0;
            if (page.tree && page.tree->elementRect(e, &x, &y, &w, &h)) y -= page.viewTop;
            auto list = JS_NewArray(ctx);
            int i = 0;
            for (float v : {x, y, w, h})
                if (JS_SetPropertyUint32(ctx, list, i++, JS_NewFloat64(ctx, v)) < 0) {
                    JS_FreeValue(ctx, list);
                    return JS_EXCEPTION;
                }
            return list;
        }
        return JS_UNDEFINED;
    }
    static uint64_t cpuTime()
    {
        timespec ts{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts)) return base::nowMs();
        return uint64_t(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
    }
    static int interrupt(JSRuntime*, void* data)
    {
        auto* s = static_cast<Script*>(data);
        if (s->page.cancel.load() || base::nowMs() >= s->cutoff || cpuTime() >= s->cpuLimit)
            s->interrupted = true;
        return s->interrupted;
    }
    void begin(unsigned budget)
    {
        JS_UpdateStackTop(runtime);
        calls = 0;
        // Do not charge time spent descheduled behind the compositor to
        // short callbacks. An independent wall deadline still bounds them.
        cpuLimit = cpuTime() + budget;
        cutoff = base::nowMs() + budget + std::min(budget * 3, 1200u);
    }
    void exception(const string& source)
    {
        auto err = JS_GetException(ctx);
        if (!interrupted) page.message(source + " — " + fromJS(ctx, err, 300), true);
        JS_FreeValue(ctx, err);
    }
    void drain()
    {
        for (int i = 0; i < 96 && !interrupted && JS_IsJobPending(runtime); ++i) {
            JSContext* job = nullptr;
            int result = JS_ExecutePendingJob(runtime, &job);
            if (result < 0) exception("Promise");
            if (result == 0 || interrupt(runtime, this)) break;
        }
        if (interrupted && !page.paused) {
            page.paused = true;
            page.message("JavaScript зупинено за лімітом часу", true);
            page.wake = 0;
        } else if (JS_IsJobPending(runtime))
            page.wake = base::nowMs();
    }
    bool send(const string& kind, Element* target = nullptr, const string& data = {}, int x = 0, int y = 0)
    {
        if (interrupted || JS_IsUndefined(deliver)) return false;
        JSValue args[] = {toJS(ctx, kind), id(target), toJS(ctx, data), JS_NewInt32(ctx, x), JS_NewInt32(ctx, y)};
        auto result = JS_Call(ctx, deliver, JS_UNDEFINED, 5, args);
        for (auto arg : args)
            JS_FreeValue(ctx, arg);
        bool canceled = false;
        if (JS_IsException(result))
            exception(kind);
        else
            canceled = JS_ToBool(ctx, result) > 0;
        JS_FreeValue(ctx, result);
        drain();
        return canceled;
    }
    bool init()
    {
        string source;
        if (!base::readFile("/Applications/browser.miniapp/platform.js", &source, 256u << 10)) return false;
        if (graphicsAvailable()) {
            string driver;
            auto at = source.find("/* WebGL driver */");
            if (at != string::npos && base::readFile("/Applications/browser.miniapp/webgl.js", &driver, 80u << 10))
                source.insert(at, driver);
        }
        runtime = JS_NewRuntime();
        if (!runtime) return false;
        JS_SetMemoryLimit(runtime, 32u << 20);
        JS_SetMaxStackSize(runtime, 128u << 10);
        JS_SetCanBlock(runtime, false);
        started = base::nowMs();
        begin(2000);
        JS_SetInterruptHandler(runtime, interrupt, this);
        ctx = JS_NewContext(runtime);
        if (!ctx) return false;
        JS_SetContextOpaque(ctx, this);
        auto init = JS_Eval(ctx, source.c_str(), source.size(), "platform.js", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(init)) {
            exception("platform.js");
            return false;
        }
        JSValue args[] = {JS_NewCFunction(ctx, native, "native", 5), JS_NewBool(ctx, page.allowHandlers),
                          JS_NewBool(ctx, page.allowEval)};
        deliver = JS_Call(ctx, init, JS_UNDEFINED, 3, args);
        JS_FreeValue(ctx, init);
        for (auto arg : args)
            JS_FreeValue(ctx, arg);
        if (JS_IsException(deliver)) {
            exception("platform.js");
            return false;
        }
        return JS_IsFunction(ctx, deliver);
    }
    void evaluate(const ScriptSource& source)
    {
        // Parsing a large bundle under TCG can dominate the load time.
        // It happens on the loader, with cancellation independent of size.
        begin(1800 + std::min<size_t>(5500, source.code.size() / 120));
        send("current", source.module ? nullptr : source.element);
        if (interrupted) return;
        auto result = JS_Eval(ctx, source.code.c_str(), source.code.size(), source.name.c_str(),
                              source.module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(result))
            exception(source.name);
        else
            page.executed++;
        JS_FreeValue(ctx, result);
        drain();
    }
};

void Page::startScripts(const vector<ScriptSource>& sources)
{
    auto engine = std::make_shared<Script>(*this);
    if (!engine->init()) {
        message("Не вдалося запустити QuickJS", true);
        paused = true;
        return;
    }
    script = engine;
    uint64_t deadline = base::nowMs() + 12000;
    for (const auto& source : sources) {
        if (paused || cancel.load()) return;
        if (base::nowMs() > deadline) {
            message("JavaScript page time limit", true);
            paused = true;
            return;
        }
        engine->evaluate(source);
    }
    readyPending = !paused && !cancel.load();
}

bool Page::dispatch(const string& kind, Element* target, const string& data, int x, int y)
{
    if (!script || paused || cancel.load()) return false;
    // A WebGL renderer typically compiles its initial shaders and uploads
    // the scene on the first animation callbacks, not at script evaluation.
    unsigned budget = kind == "tick" ? (gpu ? 210 : 95) : kind == "ready" ? 440 : 180;
    if (gpu && kind == "tick" && !x && script->warmup) {
        --script->warmup;
        budget = 950;
    }
    script->begin(budget);
    bool handled = script->send(kind, target, data, x, y);
    if (onActivity) onActivity();
    return handled;
}
}
