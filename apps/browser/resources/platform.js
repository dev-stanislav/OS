// One closure per document. The only native object in the realm is the
// private bridge argument. Handles are indices into this document, never
// process addresses. No shell, filesystem or QuickJS standard modules.
(function (native, allowHandlers, allowEval) {
    'use strict';

    const win = globalThis;
    const Handle = Symbol('node');
    const wrappers = new Map();
    const listeners = new WeakMap();
    const clock = () => native('now');
    const Handler = Function;
    const log = (parts, failed = false) => {
        const strings = parts.map(part => {
            if (part && typeof part === 'object') {
                if (part instanceof Error) return String(part) + '\n' + (part.stack || '');
                try { return JSON.stringify(part) ?? String(part); } catch {}
            }
            return String(part);
        });
        native('log', 0, strings.join(' ').slice(0, 420), +failed);
    };
    const report = error => log([error], true);
    const run = (fn, target, args) => {
        try { return fn.apply(target, args); } catch (error) { report(error); }
    };

    class Event {
        constructor(type, options = {}) {
            this.type = String(type);
            this.bubbles = !!options.bubbles;
            this.cancelable = !!options.cancelable;
            this.timeStamp = clock();
            this.target = this.currentTarget = null;
            this.defaultPrevented = this.cancelBubble = false;
            this.eventPhase = 0;
            this.isTrusted = false;
        }
        preventDefault() { if (this.cancelable && !this._passive) this.defaultPrevented = true; }
        stopPropagation() { this.cancelBubble = true; }
        stopImmediatePropagation() { this.cancelBubble = this._stop = true; }
        get returnValue() { return !this.defaultPrevented; }
        set returnValue(value) { if (!value) this.preventDefault(); }
        composedPath() { return [...(this._path || [])]; }
        initEvent(type, bubbles, cancelable) {
            this.type = String(type);
            this.bubbles = !!bubbles;
            this.cancelable = !!cancelable;
        }
    }
    class CustomEvent extends Event {
        constructor(type, options = {}) { super(type, options); this.detail = options.detail ?? null; }
        initCustomEvent(type, bubbles, cancelable, detail) {
            this.initEvent(type, bubbles, cancelable);
            this.detail = detail;
        }
    }
    class MouseEvent extends Event {
        constructor(type, options = {}) {
            super(type, options);
            this.clientX = this.x = this.pageX = options.clientX || 0;
            this.clientY = this.y = options.clientY || 0;
            this.pageY = this.y + win.scrollY;
            this.button = options.button || 0;
            this.buttons = options.buttons || 0;
            this.pointerType = 'mouse';
            this.pointerId = 1;
            this.isPrimary = true;
            this.detail = options.detail || 0;
            this.ctrlKey = !!options.ctrlKey;
            this.altKey = !!options.altKey;
            this.shiftKey = !!options.shiftKey;
            this.metaKey = !!options.metaKey;
        }
        get offsetX() { return this.x - (this.target?.getBoundingClientRect?.().left || 0); }
        get offsetY() { return this.y - (this.target?.getBoundingClientRect?.().top || 0); }
    }
    class KeyboardEvent extends Event {
        constructor(type, options = {}) {
            super(type, options);
            this.key = options.key || '';
            this.code = options.code || this.key;
            this.keyCode = this.which = options.keyCode || 0;
            this.shiftKey = !!options.shiftKey;
            this.repeat = !!options.repeat;
            this.metaKey = this.altKey = this.ctrlKey = false;
        }
    }
    class EventTarget {
        addEventListener(type, callback, options = {}) {
            if (callback == null) return;
            const target = this || win;
            if (!listeners.has(target)) listeners.set(target, new Map());
            const events = listeners.get(target);
            type = String(type);
            if (!events.has(type)) events.set(type, []);
            const list = events.get(type);
            const capture = options === true || !!options?.capture;
            if (list.some(item => item.callback === callback && item.capture === capture)) return;
            list.push({ callback, capture, once: !!options?.once, passive: !!options?.passive });
        }
        removeEventListener(type, callback, options = {}) {
            const list = listeners.get(this || win)?.get(String(type));
            if (!list) return;
            const capture = options === true || !!options?.capture;
            const index = list.findIndex(item => item.callback === callback && item.capture === capture);
            if (index >= 0) list.splice(index, 1);
        }
        dispatchEvent(event) {
            const path = [this || win];
            let parent = path[0];
            while (parent instanceof Node && parent !== document && (parent = parent.parentNode)) path.push(parent);
            if (path[path.length - 1] === document) path.push(win);
            event.target = path[0];
            event._path = path;
            const invoke = (current, capture) => {
                event.currentTarget = current;
                event.eventPhase = current === path[0] ? 2 : capture ? 1 : 3;
                const list = listeners.get(current)?.get(event.type);
                if (list) {
                    for (const entry of [...list]) {
                        if (event._stop || capture !== entry.capture || !list.includes(entry)) continue;
                        if (entry.once) list.splice(list.indexOf(entry), 1);
                        event._passive = entry.passive;
                        if (typeof entry.callback === 'function') run(entry.callback, current, [event]);
                        else if (entry.callback?.handleEvent) run(entry.callback.handleEvent, entry.callback, [event]);
                        event._passive = false;
                    }
                }
                if (capture || event._stop) return;
                const key = 'on' + event.type;
                let handler = current[key];
                if (handler === undefined && allowHandlers && current instanceof Element) {
                    const code = current.getAttribute(key);
                    if (code) {
                        try { handler = Handler('event', code); } catch (error) { report(error); }
                    }
                }
                if (typeof handler === 'function' && run(handler, current, [event]) === false)
                    event.preventDefault();
            };
            for (let i = path.length - 1; i > 0 && !event.cancelBubble; --i) invoke(path[i], true);
            if (!event.cancelBubble) {
                invoke(path[0], true);
                if (!event._stop) invoke(path[0], false);
            }
            if (event.bubbles)
                for (let i = 1; i < path.length && !event.cancelBubble; ++i) invoke(path[i], false);
            event.currentTarget = null;
            event.eventPhase = 0;
            return !event.defaultPrevented;
        }
    }

    function wrap(id) {
        if (!id) return null;
        if (!wrappers.has(id)) {
            const type = native('type', id);
            let ctor = type === 9 ? Document : type === 1 ? Element : type === 3 ? Text : Node;
            if (type === 1 && native('tag', id) === 'canvas') ctor = HTMLCanvasElement;
            wrappers.set(id, new ctor(id));
        }
        return wrappers.get(id);
    }
    const idOf = node => node?.[Handle] || 0;
    const collection = ids => {
        const list = ids.map(wrap);
        Object.defineProperty(list, 'item', { value: index => list[index] || null });
        Object.defineProperty(list, 'namedItem', { value: key => list.find(n => n.id === key || n.name === key) || null });
        return list;
    };
    const asNode = item => item instanceof Node ? item : document.createTextNode(String(item));
    const escapeCSS = s => String(s).replace(/[^a-zA-Z0-9_-]/g, ch => '\\' + ch);
    class Node extends EventTarget {
        constructor(id) { super(); Object.defineProperty(this, Handle, { value: id }); }
        get nodeType() { return native('type', idOf(this)); }
        get nodeName() { return this.tagName || ({ 9: '#document', 3: '#text', 8: '#comment' })[this.nodeType] || ''; }
        get ownerDocument() { return this === document ? null : document; }
        get parentNode() { return wrap(native('parent', idOf(this))); }
        get parentElement() { const p = this.parentNode; return p instanceof Element ? p : null; }
        get firstChild() { return wrap(native('first', idOf(this))); }
        get lastChild() { return wrap(native('last', idOf(this))); }
        get previousSibling() { return wrap(native('prev', idOf(this))); }
        get nextSibling() { return wrap(native('next', idOf(this))); }
        get previousElementSibling() {
            let n = this.previousSibling;
            while (n && !(n instanceof Element)) n = n.previousSibling;
            return n;
        }
        get nextElementSibling() {
            let n = this.nextSibling;
            while (n && !(n instanceof Element)) n = n.nextSibling;
            return n;
        }
        get childNodes() { return collection(native('childNodes', idOf(this))); }
        get children() { return collection(native('children', idOf(this))); }
        get firstElementChild() { return this.children[0] || null; }
        get lastElementChild() { return this.children.at(-1) || null; }
        get childElementCount() { return this.children.length; }
        get textContent() { return native('text', idOf(this)); }
        set textContent(value) { native('setText', idOf(this), String(value ?? '')); }
        get nodeValue() { return this.nodeType === 3 ? this.textContent : null; }
        set nodeValue(v) { if (this.nodeType === 3) this.textContent = v; }
        get isConnected() { return document.contains(this); }
        contains(node) { return native('contains', idOf(this), idOf(node)); }
        hasChildNodes() { return !!this.firstChild; }
        remove() { native('remove', idOf(this)); }
        removeChild(child) {
            if (child?.parentNode !== this) throw new TypeError('not a child');
            child.remove();
            return child;
        }
        insertBefore(child, ref) {
            if (!(child instanceof Node)) throw new TypeError('expected a Node');
            if (child._fragment) {
                for (const item of child.childNodes) this.insertBefore(item, ref);
            } else native('insert', idOf(this), idOf(child), idOf(ref));
            return child;
        }
        appendChild(child) { return this.insertBefore(child, null); }
        append(...items) { items.forEach(item => this.appendChild(asNode(item))); }
        prepend(...items) {
            const ref = this.firstChild;
            items.forEach(item => this.insertBefore(asNode(item), ref));
        }
        before(...items) { items.forEach(item => this.parentNode?.insertBefore(asNode(item), this)); }
        after(...items) {
            const ref = this.nextSibling;
            items.forEach(item => this.parentNode?.insertBefore(asNode(item), ref));
        }
        replaceWith(...items) { this.before(...items); this.remove(); }
        replaceChildren(...items) { this.textContent = ''; this.append(...items); }
        replaceChild(child, old) { this.insertBefore(child, old); return this.removeChild(old); }
        cloneNode(deep = false) {
            if (this instanceof Text) return document.createTextNode(this.data);
            const copy = document.createElement(this.localName);
            for (const key of this.getAttributeNames()) copy.setAttribute(key, this.getAttribute(key));
            if (deep) for (const child of this.childNodes)
                if (child instanceof Text || child instanceof Element) copy.appendChild(child.cloneNode(true));
            return copy;
        }
        querySelector(s) { return wrap(native('one', idOf(this), String(s))); }
        querySelectorAll(s) { return collection(native('all', idOf(this), String(s))); }
        getElementsByTagName(tag) { return this.querySelectorAll(tag); }
        getElementsByClassName(text) {
            return this.querySelectorAll('.' + String(text).trim().split(/\s+/).map(escapeCSS).join('.'));
        }
    }
    Object.assign(Node, { ELEMENT_NODE: 1, TEXT_NODE: 3, DOCUMENT_NODE: 9 });
    class Text extends Node {
        get data() { return this.textContent; }
        set data(v) { this.textContent = v; }
        get length() { return this.data.length; }
        appendData(v) { this.data += String(v); }
    }

    const kebab = key => String(key).replace(/[A-Z]/g, ch => '-' + ch.toLowerCase());
    const camel = key => key.replace(/-([a-z])/g, (_, ch) => ch.toUpperCase());
    const styles = new WeakMap(), datasets = new WeakMap(), tokens = new WeakMap();
    function declarations(el) {
        const result = new Map();
        for (const part of (el.getAttribute('style') || '').split(/;(?![^()]*\))/)) {
            const i = part.indexOf(':');
            if (i > 0) result.set(part.slice(0, i).trim(), part.slice(i + 1).trim());
        }
        return result;
    }
    function styleFor(el) {
        const api = {
            get cssText() { return el.getAttribute('style') || ''; },
            set cssText(v) { el.setAttribute('style', v); },
            get length() { return declarations(el).size; },
            item(i) { return [...declarations(el).keys()][i] || ''; },
            getPropertyValue(key) { return declarations(el).get(key) || ''; },
            setProperty(key, value, priority = '') {
                const props = declarations(el);
                if (value === '' || value == null) {
                    if (!props.delete(key)) return;
                } else {
                    const next = String(value) + (priority === 'important' ? ' !important' : '');
                    if (props.get(key) === next) return;
                    props.set(key, next);
                }
                this.cssText = [...props].map(([k, v]) => k + ': ' + v + ';').join(' ');
            },
            removeProperty(key) {
                const old = this.getPropertyValue(key);
                this.setProperty(key, '');
                return old;
            }
        };
        return new Proxy(api, {
            get: (o, key) => key in o ? o[key] : o.getPropertyValue(kebab(key)),
            set(o, key, value) {
                if (key === 'cssText') o.cssText = value;
                else o.setProperty(kebab(key), value);
                return true;
            }
        });
    }
    class DOMTokenList {
        constructor(element) { this.element = element; }
        get value() { return this.element.className; }
        set value(v) { this.element.className = v; }
        get tokens() { return this.value.trim().split(/\s+/).filter(Boolean); }
        get length() { return this.tokens.length; }
        item(index) { return this.tokens[index] || null; }
        contains(name) { return this.tokens.includes(String(name)); }
        add(...names) { this.value = [...new Set([...this.tokens, ...names])].join(' '); }
        remove(...names) {
            if (names.some(n => this.contains(n))) this.value = this.tokens.filter(n => !names.includes(n)).join(' ');
        }
        toggle(name, force = !this.contains(name)) {
            if (force) this.add(name); else this.remove(name);
            return !!force;
        }
        replace(from, to) {
            if (!this.contains(from)) return false;
            this.value = this.tokens.map(n => n === from ? to : n).join(' ');
            return true;
        }
        [Symbol.iterator]() { return this.tokens[Symbol.iterator](); }
        forEach(callback, that) { this.tokens.forEach(callback, that); }
        toString() { return this.value; }
    }
    class Element extends Node {
        get localName() { return native('tag', idOf(this)); }
        get tagName() { return this.localName.toUpperCase(); }
        get innerText() { return this.textContent; }
        set innerText(value) { this.textContent = value; }
        get innerHTML() { return native('html', idOf(this)); }
        set innerHTML(value) { native('markup', idOf(this), String(value ?? ''), 0, 1); }
        get outerHTML() { return native('outer', idOf(this)); }
        set outerHTML(value) { this.insertAdjacentHTML('beforebegin', value); this.remove(); }
        insertAdjacentHTML(position, value) {
            let parent = this, ref = null;
            switch (position.toLowerCase()) {
            case 'beforebegin': parent = this.parentNode; ref = this; break;
            case 'afterbegin': ref = this.firstChild; break;
            case 'beforeend': break;
            case 'afterend': parent = this.parentNode; ref = this.nextSibling; break;
            default: throw new SyntaxError('invalid position');
            }
            if (parent) native('markup', idOf(parent), String(value), idOf(ref), 0);
        }
        getAttribute(key) { return native('attr', idOf(this), String(key).toLowerCase()); }
        setAttribute(key, value) { native('set', idOf(this), String(key).toLowerCase(), String(value)); }
        hasAttribute(key) { return this.getAttribute(key) !== null; }
        removeAttribute(key) { native('unset', idOf(this), String(key).toLowerCase()); }
        getAttributeNames() { return native('attrs', idOf(this)); }
        get attributes() { return this.getAttributeNames().map(name => ({ name, value: this.getAttribute(name) })); }
        toggleAttribute(key, force = !this.hasAttribute(key)) {
            if (force) { if (!this.hasAttribute(key)) this.setAttribute(key, ''); }
            else this.removeAttribute(key);
            return !!force;
        }
        setAttributeNS(ns, key, value) { this.setAttribute(key, value); }
        getAttributeNS(ns, key) { return this.getAttribute(key); }
        matches(selector) { return native('matches', idOf(this), String(selector)); }
        closest(selector) {
            for (let e = this; e; e = e.parentElement) if (e.matches(selector)) return e;
            return null;
        }
        get style() {
            if (!styles.has(this)) styles.set(this, styleFor(this));
            return styles.get(this);
        }
        set style(value) { this.style.cssText = value; }
        get classList() {
            if (!tokens.has(this)) tokens.set(this, new DOMTokenList(this));
            return tokens.get(this);
        }
        get dataset() {
            if (!datasets.has(this)) datasets.set(this, new Proxy(Object.create(null), {
                get: (_, k) => this.getAttribute('data-' + kebab(k)) ?? undefined,
                set: (_, k, v) => { this.setAttribute('data-' + kebab(k), v); return true; },
                deleteProperty: (_, k) => { this.removeAttribute('data-' + kebab(k)); return true; },
                has: (_, k) => this.hasAttribute('data-' + kebab(k)),
                ownKeys: () => this.getAttributeNames().filter(k => k.startsWith('data-')).map(k => camel(k.slice(5))),
                getOwnPropertyDescriptor: () => ({ enumerable: true, configurable: true })
            }));
            return datasets.get(this);
        }
        get value() { return native('value', idOf(this)); }
        set value(value) { native('setValue', idOf(this), String(value)); }
        get hash() { const url = this.href; return url.includes('#') ? '#' + url.split('#').slice(1).join('#') : ''; }
        get form() { return this.closest('form'); }
        get elements() { return this.querySelectorAll('input,button,select,textarea'); }
        getBoundingClientRect() {
            const [x, y, width, height] = native('rect', idOf(this));
            return { x, y, left: x, top: y, right: x + width, bottom: y + height, width, height };
        }
        get clientWidth() { return this === document.documentElement ? win.innerWidth : this.offsetWidth; }
        get clientHeight() { return this === document.documentElement ? win.innerHeight : this.offsetHeight; }
        get offsetWidth() { return Math.round(this.getBoundingClientRect().width); }
        get offsetHeight() { return Math.round(this.getBoundingClientRect().height); }
        get offsetLeft() { return Math.round(this.getBoundingClientRect().left); }
        get offsetTop() { return Math.round(this.getBoundingClientRect().top + win.scrollY); }
        get scrollHeight() {
            return this === document.documentElement || this === document.body ? native('extent') : this.offsetHeight;
        }
        get scrollTop() { return this === document.documentElement || this === document.body ? win.scrollY : 0; }
        set scrollTop(v) { win.scrollTo(0, v); }
        scrollIntoView() { win.scrollTo(0, this.offsetTop); }
        focus() {
            native('focus', idOf(this), 1);
            this.dispatchEvent(new Event('focus'));
        }
        blur() {
            if (document.activeElement === this) native('focus', idOf(this), 0);
            this.dispatchEvent(new Event('blur'));
        }
        click() {
            if (this.disabled) return;
            const ok = this.dispatchEvent(new MouseEvent('click', { bubbles: true, cancelable: true }));
            if (ok && this.localName === 'a' && this.href) location.assign(this.href);
        }
    }
    for (const key of ['id', 'className', 'name', 'type', 'title', 'role', 'placeholder', 'alt', 'target',
                        'lang', 'rel', 'method', 'action', 'htmlFor', 'tabIndex', 'text', 'src', 'href']) {
        const attr = ({ className: 'class', htmlFor: 'for' })[key] || key;
        Object.defineProperty(Element.prototype, key, {
            get() {
                if (key === 'text') return this.textContent;
                const v = this.getAttribute(attr) || '';
                if ((key === 'href' || key === 'src') && v) return native('resolve', 0, v, document.baseURI) || v;
                return v;
            },
            set(v) { if (key === 'text') this.textContent = v; else this.setAttribute(attr, v); }
        });
    }
    for (const key of ['hidden', 'disabled', 'checked', 'selected', 'required', 'readOnly', 'multiple', 'autofocus']) {
        Object.defineProperty(Element.prototype, key, {
            get() { return this.hasAttribute(key); },
            set(value) { this.toggleAttribute(key, !!value); }
        });
    }
    const contexts = new WeakMap();
    class CanvasGradient {
        constructor(...data) { this.params = data; this.stops = []; }
        addColorStop(offset, color) {
            if (!(offset >= 0 && offset <= 1)) throw new RangeError('color stop');
            this.stops.push([+offset, String(color)]);
            this.stops.sort((a, b) => a[0] - b[0]);
        }
        _args() { return this.params.concat(this.stops.slice(0, 8).flat()); }
    }
    class ImageData {
        constructor(first, second, third) {
            const supplied = first instanceof Uint8ClampedArray;
            this.width = (supplied ? second : first) | 0;
            this.height = (supplied ? third ?? first.length / this.width / 4 : second) | 0;
            if (this.width <= 0 || this.height <= 0 || this.width * this.height > 1048576)
                throw new RangeError('ImageData size');
            const bytes = this.width * this.height * 4;
            if (supplied && bytes !== first.length) throw new RangeError('ImageData length');
            this.data = supplied ? first : new Uint8ClampedArray(bytes);
        }
    }
    const identity = () => [1, 0, 0, 1, 0, 0];
    const initialStyle = () => ({
        fillStyle: '#000000', strokeStyle: '#000000', globalAlpha: 1, lineWidth: 1, lineCap: 'butt',
        lineJoin: 'miter', font: '10px sans-serif', textBaseline: 'alphabetic', textAlign: 'start',
        imageSmoothingEnabled: true, filter: 'none', transform: identity()
    });
    class CanvasRenderingContext2D {
        constructor(canvas) { this.canvas = canvas; this._reset(); }
        _reset() { this._state = initialStyle(); this._stack = []; }
        _do(cmd, ...args) { return native('2d', idOf(this.canvas), cmd, 0, ...args); }
        reset() { this._reset(); this._do('reset'); }
        save() {
            if (this._stack.length >= 23) return;
            this._stack.push({ ...this._state });
            this._do('save');
        }
        restore() {
            if (!this._stack.length) return;
            this._state = this._stack.pop();
            this._do('restore');
        }
        getTransform() {
            const [a, b, c, d, e, f] = this._state.transform;
            return { a, b, c, d, e, f };
        }
        setTransform(a = 1, b = 0, c = 0, d = 1, e = 0, f = 0) {
            if (typeof a === 'object') ({ a = 1, b = 0, c = 0, d = 1, e = 0, f = 0 } = a);
            const m = [a, b, c, d, e, f].map(Number);
            if (!m.every(Number.isFinite)) return;
            this._state.transform = m;
            this._do('matrix', ...m);
        }
        resetTransform() { this.setTransform(); }
        transform(a, b, c, d, e, f) {
            const [xx, xy, yx, yy, tx, ty] = this._state.transform;
            this.setTransform(xx * a + yx * b, xy * a + yy * b, xx * c + yx * d, xy * c + yy * d,
                              xx * e + yx * f + tx, xy * e + yy * f + ty);
        }
        translate(dx, dy) { this.transform(1, 0, 0, 1, +dx, +dy); }
        scale(x, y) { this.transform(+x, 0, 0, +y, 0, 0); }
        rotate(angle) {
            const s = Math.sin(angle), c = Math.cos(angle);
            this.transform(c, s, -s, c, 0, 0);
        }
        _draw(cmd, args, stroke, rule) {
            const style = stroke ? this.strokeStyle : this.fillStyle;
            const brush = style instanceof CanvasGradient ? style._args() : [0, String(style)];
            const blur = parseFloat(/^blur\(([\d.]+)px\)$/.exec(this.filter)?.[1]) || 0;
            this._do(cmd, ...args, +this.globalAlpha, +this.lineWidth, +(stroke ? this.lineCap === 'round' : rule === 'evenodd'),
                     +(this.lineJoin === 'round'), blur, ...brush);
        }
        beginPath() { this._do('begin'); }
        closePath() { this._do('close'); }
        moveTo(x, y) { this._do('move', +x, +y); }
        lineTo(x, y) { this._do('line', +x, +y); }
        quadraticCurveTo(cx, cy, x, y) { this._do('quad', +cx, +cy, +x, +y); }
        bezierCurveTo(ax, ay, bx, by, x, y) { this._do('cubic', +ax, +ay, +bx, +by, +x, +y); }
        rect(x, y, w, h) { this._do('rect', +x, +y, +w, +h); }
        roundRect(x, y, w, h, radius = 0) { this._do('rrect', +x, +y, +w, +h, +(radius[0] ?? radius)); }
        ellipse(x, y, rx, ry, rotation, start, end, anticlockwise = false) {
            if (rx < 0 || ry < 0) throw new RangeError('negative radius');
            this._do('ellipse', +x, +y, +rx, +ry, +rotation, +start, +end, +!!anticlockwise);
        }
        arc(x, y, radius, start, end, anticlockwise) {
            this.ellipse(x, y, radius, radius, 0, start, end, anticlockwise);
        }
        clip() { this._do('clip'); }
        fill(rule) { this._draw('fill', [], false, rule); }
        stroke() { this._draw('stroke', [], true); }
        fillRect(x, y, w, h) { this._draw('fillRect', [+x, +y, +w, +h], false); }
        strokeRect(x, y, w, h) { this._draw('strokeRect', [+x, +y, +w, +h], true); }
        clearRect(x, y, w, h) { this._do('clear', +x, +y, +w, +h); }
        createLinearGradient(x0, y0, x1, y1) { return new CanvasGradient(1, +x0, +y0, +x1, +y1); }
        createRadialGradient(x0, y0, r0, x1, y1, r1) { return new CanvasGradient(2, +x1, +y1, +x1 + +r1, +y1); }
        _size() { return Number(/([\d.]+)px/.exec(this.font)?.[1]) || 10; }
        measureText(value) { return { width: this._do('width', String(value), this._size()) }; }
        fillText(text, x, y) {
            const size = this._size();
            const offset = ({ top: .8, hanging: .75, middle: .3, bottom: -.2 })[this.textBaseline] || 0;
            const align = ({ left: 0, right: 1, end: 1, center: .5 })[this.textAlign] || 0;
            this._do('text', String(text), size, +x, +y + offset * size, align, +this.globalAlpha, String(this.fillStyle));
        }
        drawImage(img, ...args) {
            if (![2, 4, 8].includes(args.length)) throw new TypeError('drawImage arguments');
            native('2d', idOf(this.canvas), 'image', idOf(img), +this.globalAlpha, +this.imageSmoothingEnabled,
                   ...args.map(Number));
        }
        createImageData(w, h) { return w instanceof ImageData ? new ImageData(w.width, w.height) : new ImageData(w, h); }
        getImageData(x, y, w, h) {
            return new ImageData(new Uint8ClampedArray(this._do('get', +x, +y, +w, +h)), w, h);
        }
        putImageData(image, x, y) {
            const pixels = image.data;
            const buffer = pixels.byteLength === pixels.buffer.byteLength ? pixels.buffer : pixels.slice().buffer;
            this._do('put', +x, +y, image.width, image.height, buffer);
        }
    }
    for (const key of Object.keys(initialStyle())) {
        if (key === 'transform') continue;
        Object.defineProperty(CanvasRenderingContext2D.prototype, key, {
            get() { return this._state[key]; },
            set(v) { this._state[key] = v; }
        });
    }
    let openWebGL = null;
    /* WebGL driver */
    class HTMLCanvasElement extends Element {
        get width() { return Number(this.getAttribute('width') ?? 300); }
        set width(value) { this.setAttribute('width', Math.max(0, value | 0)); }
        get height() { return Number(this.getAttribute('height') ?? 150); }
        set height(value) { this.setAttribute('height', Math.max(0, value | 0)); }
        setAttribute(key, value) {
            super.setAttribute(key, value);
            if (key === 'width' || key === 'height') contexts.get(this)?._reset();
        }
        getContext(type, options) {
            const twoD = type === '2d', webgl = type === 'webgl' || type === 'experimental-webgl';
            if (!twoD && !webgl) return null;
            let ctx = contexts.get(this);
            if (ctx) return twoD === (ctx instanceof CanvasRenderingContext2D) ? ctx : null;
            ctx = twoD ? new CanvasRenderingContext2D(this) : openWebGL?.(this, options) ?? null;
            if (ctx) contexts.set(this, ctx);
            return ctx;
        }
    }
    Object.assign(win, { CanvasRenderingContext2D, CanvasGradient, ImageData });
    let readyState = 'loading', currentScript = null, hidden = false;
    class Document extends Node {
        get documentElement() { return wrap(native('root')); }
        get body() { return wrap(native('body')); }
        get head() { return wrap(native('head')); }
        get title() { return this.querySelector('title')?.textContent || ''; }
        set title(v) {
            let el = this.querySelector('title');
            if (!el && this.head) {
                el = this.createElement('title');
                this.head.appendChild(el);
            }
            if (el) el.textContent = v;
            native('setTitle', 0, String(v));
        }
        get activeElement() { return wrap(native('active')); }
        get defaultView() { return win; }
        get URL() { return location.href; }
        get baseURI() { return native('base'); }
        get location() { return location; }
        set location(v) { location.assign(v); }
        get readyState() { return readyState; }
        get currentScript() { return currentScript; }
        get scripts() { return this.querySelectorAll('script'); }
        get forms() { return this.querySelectorAll('form'); }
        get links() { return this.querySelectorAll('a[href]'); }
        get images() { return this.querySelectorAll('img'); }
        get designMode() { return 'off'; }
        get characterSet() { return 'UTF-8'; }
        get contentType() { return 'text/html'; }
        get visibilityState() { return hidden ? 'hidden' : 'visible'; }
        get hidden() { return hidden; }
        getElementById(key) { return wrap(native('byId', 0, String(key))); }
        getElementsByName(name) { return this.querySelectorAll('[name="' + escapeCSS(name) + '"]'); }
        createElement(tag) { return wrap(native('create', 0, String(tag), 0)); }
        createElementNS(ns, tag) { return wrap(native('create', 0, String(tag), +(ns === 'http://www.w3.org/2000/svg'))); }
        createTextNode(data) { return wrap(native('createText', 0, String(data))); }
        createDocumentFragment() {
            const fragment = this.createElement('ripple-fragment');
            fragment._fragment = true;
            return fragment;
        }
        createEvent(type) { return type === 'CustomEvent' ? new CustomEvent('') : new Event(''); }
        write(...args) {
            const before = currentScript?.nextSibling;
            if (currentScript && this.body?.contains(currentScript))
                native('markup', idOf(currentScript.parentNode), args.join(''), idOf(before), 0);
            else this.body?.insertAdjacentHTML('beforeend', args.join(''));
        }
        writeln(...args) { this.write(...args, '\n'); }
    }
    const document = wrap(1);

    class URLSearchParams {
        constructor(init = '') {
            this._list = [];
            if (typeof init === 'string') {
                const decode = text => decodeURIComponent(text.replace(/\+/g, ' '));
                for (const pair of init.replace(/^\?/, '').split('&')) {
                    if (!pair) continue;
                    const [name, ...rest] = pair.split('=');
                    this.append(decode(name), decode(rest.join('=')));
                }
            } else for (const [k, v] of init[Symbol.iterator] ? init : Object.entries(init)) this.append(k, v);
        }
        append(key, value) { this._list.push([String(key), String(value)]); }
        get(key) { return this._list.find(p => p[0] === String(key))?.[1] ?? null; }
        getAll(key) { return this._list.filter(p => p[0] === String(key)).map(p => p[1]); }
        has(key) { return this.get(key) !== null; }
        delete(key) { this._list = this._list.filter(p => p[0] !== String(key)); }
        set(key, value) { this.delete(key); this.append(key, value); }
        toString() {
            const enc = v => encodeURIComponent(v).replace(/%20/g, '+');
            return this._list.map(p => p.map(enc).join('=')).join('&');
        }
        entries() { return this._list[Symbol.iterator](); }
        keys() { return this._list.map(p => p[0])[Symbol.iterator](); }
        values() { return this._list.map(p => p[1])[Symbol.iterator](); }
        [Symbol.iterator]() { return this.entries(); }
        forEach(fn, that) { for (const [k, v] of this._list) fn.call(that, v, k, this); }
    }
    class URL {
        constructor(input, base) {
            let href = String(input);
            if (base !== undefined) href = native('resolve', 0, href, String(base));
            const match = /^([a-z][\w+.-]*:)\/\/([^/?#]*)([^?#]*)(\?[^#]*)?(#.*)?$/i.exec(href);
            if (!match) throw new TypeError('Invalid URL');
            this.protocol = match[1];
            this.host = match[2];
            this.hostname = this.host.replace(/:\d+$/, '');
            this.port = this.host.slice(this.hostname.length + 1);
            this.pathname = match[3] || '/';
            this.searchParams = new URLSearchParams(match[4]);
            this.hash = match[5] || '';
        }
        get origin() { return this.protocol === 'file:' ? 'null' : this.protocol + '//' + this.host; }
        get search() { const value = String(this.searchParams); return value ? '?' + value : ''; }
        set search(value) { this.searchParams = new URLSearchParams(value); }
        get href() { return this.protocol + '//' + this.host + this.pathname + this.search + this.hash; }
        set href(value) { Object.assign(this, new URL(value)); }
        toString() { return this.href; }
        toJSON() { return this.href; }
    }
    const location = {
        get href() { const url = native('url'); return url.startsWith('/') ? 'file://' + url : url; },
        set href(v) { this.assign(v); },
        get hash() { return this.href.includes('#') ? '#' + this.href.split('#').slice(1).join('#') : ''; },
        set hash(v) { this.assign('#' + String(v).replace(/^#/, '')); },
        assign(url) { native('go', 0, String(url)); },
        replace(url) { this.assign(url); },
        toString() { return this.href; }
    };
    for (const key of ['origin', 'host', 'hostname', 'port', 'pathname', 'protocol', 'search'])
        Object.defineProperty(location, key, { get() { return new URL(this.href)[key]; } });

    const timers = new Map(), requests = new Map();
    let sequence = 0, ticking = false;
    function arm() {
        if (ticking) return; // timer mutations in a batch share one native wake-up
        // While an async frame is pending, ordinary timers still run.
        let next = Infinity, frame = Infinity;
        for (const item of timers.values()) {
            if (item.frame) frame = Math.min(item.when, frame);
            else next = Math.min(item.when, next);
        }
        const now = clock();
        const delay = when => when === Infinity ? -1 : Math.max(0, Math.ceil(when - now));
        native('wake', 0, delay(next), delay(frame));
    }
    function schedule(fn, delay, repeat, frame, args) {
        if (timers.size >= 128) throw new RangeError('too many timers');
        if (typeof fn !== 'function') {
            if (!allowEval) throw new TypeError('string timers blocked by content policy');
            fn = Handler(String(fn));
        }
        delay = Math.max(repeat ? 16 : 0, Math.min(2147483647, Number(delay) || 0));
        const id = ++sequence;
        timers.set(id, { fn, args, when: clock() + delay, repeat, delay, frame });
        arm();
        return id;
    }
    function tick(drawing) {
        const now = clock();
        let budget = 24;
        ticking = true;
        try {
            for (const [id, timer] of [...timers]) {
                if (!timers.has(id) || timer.when > now || (drawing && timer.frame)) continue;
                if (timer.repeat) timer.when = now + timer.delay;
                else timers.delete(id);
                run(timer.fn, win, timer.frame ? [now] : timer.args);
                if (--budget === 0) break;
            }
        } finally {
            ticking = false;
            arm();
        }
    }
    const cancelTimer = id => { timers.delete(Number(id)); arm(); };

    class Response {
        constructor(body = '', init = {}) {
            this._body = String(body);
            this.status = init.status ?? 200;
            this.ok = this.status >= 200 && this.status < 300;
            this.url = init.url || '';
            this.bodyUsed = false;
        }
        async text() {
            if (this.bodyUsed) throw new TypeError('body already read');
            this.bodyUsed = true;
            return this._body;
        }
        async json() { return JSON.parse(await this.text()); }
        clone() {
            if (this.bodyUsed) throw new TypeError('body already read');
            return new Response(this._body, this);
        }
    }
    function fetch(input, init = {}) {
        return new Promise((resolve, reject) => {
            const target = String(input?.url ?? input);
            const id = ++sequence;
            if (String(init.method ?? input?.method ?? 'GET').toUpperCase() !== 'GET' ||
                init.body != null || init.signal?.aborted || !native('fetch', 0, target, id))
                return reject(new TypeError('only same-origin HTTP(S) GET is available'));
            requests.set(id, { resolve, reject, url: native('resolve', 0, target, document.baseURI) });
        });
    }
    class XMLHttpRequest extends EventTarget {
        constructor() {
            super();
            this.readyState = this.status = 0;
            this.response = null;
            this.responseText = this.responseType = '';
            this._rev = 0;
        }
        _state(state) { this.readyState = state; this.dispatchEvent(new Event('readystatechange')); }
        open(method, url, async = true) {
            if (!async || String(method).toUpperCase() !== 'GET') throw new TypeError('async GET only');
            this._url = String(url);
            ++this._rev;
            this._state(1);
        }
        send(body = null) {
            const rev = ++this._rev;
            fetch(this._url, { body }).then(async response => {
                if (rev !== this._rev) return;
                this.status = response.status;
                this.responseURL = response.url;
                this._state(2);
                this.responseText = await response.text();
                if (rev !== this._rev) return;
                this._state(3);
                this.response = this.responseText;
                if (this.responseType === 'json') {
                    try { this.response = JSON.parse(this.responseText); } catch { this.response = null; }
                }
                this._state(4);
                this.dispatchEvent(new Event('load'));
                this.dispatchEvent(new Event('loadend'));
            }, () => {
                if (rev !== this._rev) return;
                this.status = 0;
                this._state(4);
                this.dispatchEvent(new Event('error'));
                this.dispatchEvent(new Event('loadend'));
            });
        }
        abort() {
            ++this._rev;
            this.status = this.readyState = 0;
            this.dispatchEvent(new Event('abort'));
        }
    }
    Object.assign(XMLHttpRequest, { UNSENT: 0, OPENED: 1, HEADERS_RECEIVED: 2, LOADING: 3, DONE: 4 });

    // CSS queries use the same media evaluator as author stylesheets.
    const media = new Set();
    class MediaQueryList extends EventTarget {
        constructor(query) {
            super();
            this.media = String(query);
            this._previous = this.matches;
        }
        get matches() { return native('media', 0, this.media); }
        addListener(fn) { this.addEventListener('change', fn); }
        removeListener(fn) { this.removeEventListener('change', fn); }
        addEventListener(...args) {
            super.addEventListener(...args);
            media.add(this);
        }
        removeEventListener(...args) {
            super.removeEventListener(...args);
            if (!listeners.get(this)?.get('change')?.length && !this.onchange) media.delete(this);
        }
        set onchange(fn) { this._change = fn; if (fn) media.add(this); }
        get onchange() { return this._change; }
        _check() {
            const matches = this.matches;
            if (this._previous === matches) return;
            this._previous = matches;
            this.dispatchEvent(Object.assign(new Event('change'), { media: this.media, matches }));
        }
    }

    const observers = new Set();
    let observing = false;
    const queueObservers = () => {
        if (observing || !observers.size || readyState !== 'complete') return;
        observing = true;
        win.setTimeout(() => {
            observing = false;
            for (const obs of [...observers]) obs._check();
        }, 0);
    };
    const rect = (left, top, right, bottom) => ({
        x: left, y: top, left, top, right, bottom,
        width: Math.max(0, right - left), height: Math.max(0, bottom - top)
    });
    class ViewObserver {
        constructor(callback) {
            if (typeof callback !== 'function') throw new TypeError('expected a callback');
            this._callback = callback;
            this._watched = new Map();
        }
        observe(target) {
            if (!(target instanceof Element)) throw new TypeError('expected an element');
            if (this._watched.size >= 512 || observers.size >= 128) throw new RangeError('observer limit');
            if (!this._watched.has(target)) this._watched.set(target, null);
            observers.add(this);
            queueObservers();
        }
        unobserve(target) {
            this._watched.delete(target);
            if (!this._watched.size) observers.delete(this);
        }
        disconnect() { this._watched.clear(); observers.delete(this); }
        _check() {
            const entries = this.takeRecords();
            if (entries.length) run(this._callback, this, [entries, this]);
        }
    }
    class IntersectionObserver extends ViewObserver {
        constructor(callback, opts = {}) {
            super(callback);
            this.root = opts.root || null;
            this.rootMargin = opts.rootMargin || '0px';
            this.thresholds = [].concat(opts.threshold ?? 0).sort((a, b) => a - b);
        }
        takeRecords() {
            const results = [];
            const size = this.root?.getBoundingClientRect() || rect(0, 0, win.innerWidth, win.innerHeight);
            const margins = this.rootMargin.trim().split(/\s+/).map((s, i) =>
                (parseFloat(s) || 0) * (s.endsWith('%') ? (i % 2 ? size.width : size.height) / 100 : 1));
            const [t, r = t, b = t, l = r] = margins;
            const bounds = rect(size.left - l, size.top - t, size.right + r, size.bottom + b);
            for (const [target, old] of this._watched) {
                const box = target.getBoundingClientRect();
                const cut = rect(Math.max(box.left, bounds.left), Math.max(box.top, bounds.top),
                                 Math.min(box.right, bounds.right), Math.min(box.bottom, bounds.bottom));
                const hit = target.isConnected && cut.width > 0 && cut.height > 0;
                const ratio = hit ? cut.width * cut.height / (box.width * box.height) : 0;
                const state = hit ? this.thresholds.filter(x => x <= ratio).length : -1;
                if (state === old) continue;
                this._watched.set(target, state);
                results.push({ target, time: clock(), rootBounds: bounds, boundingClientRect: box,
                    intersectionRect: hit ? cut : rect(0, 0, 0, 0), isIntersecting: hit, intersectionRatio: ratio });
            }
            return results;
        }
    }
    class ResizeObserver extends ViewObserver {
        takeRecords() {
            const results = [];
            for (const [target, old] of this._watched) {
                const box = target.getBoundingClientRect();
                if (old && box.width === old.width && box.height === old.height) continue;
                this._watched.set(target, box);
                const dims = [{ inlineSize: box.width, blockSize: box.height }];
                results.push({ target, contentRect: box, borderBoxSize: dims, contentBoxSize: dims });
            }
            return results;
        }
    }

    // Group combining marks, flags, emoji modifiers and joined emoji for
    // clients which animate text one visible character at a time.
    class Segmenter {
        constructor(locale, options = {}) {
            this.locale = String(locale || 'uk-UA');
            this.granularity = options.granularity || 'grapheme';
            if (!['word', 'sentence', 'grapheme'].includes(this.granularity)) throw new RangeError('granularity');
        }
        resolvedOptions() { return { locale: this.locale, granularity: this.granularity }; }
        segment(text) {
            const input = String(text), parts = [];
            let pattern;
            if (this.granularity === 'word') pattern = /[\p{L}\p{N}\p{Mark}_]+|\s+|./gu;
            else if (this.granularity === 'sentence') pattern = /[^.!?]+[.!?]*\s*|[.!?]+/gu;
            else pattern = /\r\n|\p{Regional_Indicator}{2}|.[\p{Mark}\p{Emoji_Modifier}]*(?:\u200D.[\p{Mark}\p{Emoji_Modifier}]*)*/gsu;
            for (const match of input.matchAll(pattern)) {
                const item = { segment: match[0], index: match.index, input };
                if (this.granularity === 'word') item.isWordLike = /[\p{L}\p{N}]/u.test(match[0]);
                parts.push(item);
            }
            parts.containing = i => parts.find(p => p.index <= i && p.index + p.segment.length > i);
            return parts;
        }
    }
    Object.assign(win, {
        IntersectionObserver, ResizeObserver, MediaQueryList,
        matchMedia: query => new MediaQueryList(query),
        Intl: { Segmenter }
    });

    function interpolate(from, to, ratio) {
        if (typeof to === 'number' && typeof from === 'number') return from + (to - from) * ratio;
        const digits = /-?(?:\d*\.)?\d+/g;
        const values = String(from).match(digits) || [];
        if (String(from).replace(digits, '') !== String(to).replace(digits, '')) return ratio < .5 ? from : to;
        let index = 0;
        return String(to).replace(digits, number => {
            const start = Number(values[index++]);
            return String(start + (Number(number) - start) * ratio);
        });
    }
    Element.prototype.animate = function (frames, timing = {}) {
        if (!Array.isArray(frames)) {
            const count = Math.max(...Object.values(frames).map(v => [].concat(v).length));
            const map = frames;
            frames = Array.from({ length: count }, (_, i) =>
                Object.fromEntries(Object.keys(map).map(key => [key, [].concat(map[key])[i]])));
        }
        const keys = Object.keys(frames[0] || {}).filter(k => !['offset', 'easing', 'composite'].includes(k));
        const original = Object.fromEntries(keys.map(key => [key, this.style[key]]));
        if (frames.length === 1) frames.unshift(original);
        const duration = Math.max(1, Number(timing.duration ?? timing) || 0);
        let start = clock() + (Number(timing.delay) || 0), id, resolve;
        const finished = new Promise(done => { resolve = done; });
        const finish = canceled => {
            if (animation.playState !== 'running') return;
            win.cancelAnimationFrame(id);
            animation.playState = canceled ? 'idle' : 'finished';
            const final = !canceled && ['both', 'forwards'].includes(timing.fill) ? frames.at(-1) : original;
            for (const key of keys) this.style[key] = final[key];
            resolve(animation);
            const fn = canceled ? animation.oncancel : animation.onfinish;
            if (fn) run(fn, animation, [new Event(canceled ? 'cancel' : 'finish')]);
        };
        const animation = { finished, playState: 'running', cancel: () => finish(true), finish: () => finish(false) };
        const step = now => {
            const t = Math.max(0, (now - start) / duration);
            if (t >= (timing.iterations ?? 1) || frames.length < 2) return finish(false);
            const pos = (t % 1) * (frames.length - 1);
            const i = Math.floor(pos);
            for (const key of keys) this.style[key] = interpolate(frames[i][key], frames[i + 1][key], pos - i);
            id = win.requestAnimationFrame(step);
        };
        id = win.requestAnimationFrame(step);
        return animation;
    };

    // Buckets are bound to the original document URL in native code.
    // Neither changing location nor choosing a key can select another site.
    const storageKinds = new WeakMap(), storageToken = Symbol();
    const store = (object, operation, key = '', value = '') =>
        native(storageKinds.get(object), 0, operation, String(key), String(value));
    class Storage {
        constructor(kind, token) {
            if (token !== storageToken) throw new TypeError('Illegal constructor');
            storageKinds.set(this, kind);
            const proxy = new Proxy(this, {
                get: (o, k, receiver) => k in o || typeof k !== 'string' ? Reflect.get(o, k, receiver) :
                    o.getItem(k) ?? undefined,
                set(o, k, value) {
                    if (typeof k !== 'string') return Reflect.set(o, k, value);
                    o.setItem(k, value);
                    return true;
                },
                deleteProperty(o, k) { o.removeItem(k); return true; },
                has: (o, k) => k in o || o.getItem(k) !== null,
                ownKeys: o => Array.from({ length: o.length }, (_, i) => o.key(i)),
                getOwnPropertyDescriptor: (o, k) => o.getItem(k) === null ? undefined :
                    { enumerable: true, configurable: true, writable: true, value: o.getItem(k) }
            });
            storageKinds.set(proxy, kind);
            return proxy;
        }
        get length() { return store(this, 'length'); }
        key(index) { return store(this, 'key', index >>> 0); }
        getItem(key) { return store(this, 'get', String(key)); }
        setItem(key, value) {
            if (!store(this, 'set', String(key), String(value))) {
                const error = new Error('Web Storage quota exceeded');
                error.name = 'QuotaExceededError';
                throw error;
            }
        }
        removeItem(key) { store(this, 'remove', key); }
        clear() { store(this, 'clear'); }
    }
    Object.assign(win, { Storage, localStorage: new Storage('local', storageToken),
                         sessionStorage: new Storage('session', storageToken) });

    const console = {};
    for (const level of ['log', 'debug', 'info', 'warn', 'error', 'dir', 'table'])
        console[level] = (...values) => log(values, level === 'error');
    console.assert = (value, ...args) => { if (!value) log(['Assertion failed', ...args], true); };
    Object.assign(win, {
        window: win, self: win, top: win, parent: win, document, console,
        Event, CustomEvent, MouseEvent, KeyboardEvent, EventTarget, Node, Element, Text, Document,
        HTMLElement: Element, HTMLCanvasElement, DOMTokenList, URL, URLSearchParams, Response, fetch, XMLHttpRequest,
        performance: { now: clock, timeOrigin: Date.now() - clock() }, devicePixelRatio: 1,
        navigator: {
            userAgent: 'Mozilla/5.0 (MiniOS; x86) Ripple/1.1', platform: 'MiniOS',
            language: 'uk-UA', languages: ['uk-UA', 'uk', 'en'], cookieEnabled: false, maxTouchPoints: 0
        },
        CSS: { escape: escapeCSS },
        alert: value => native('alert', 0, String(value)),
        setTimeout: (fn, delay, ...args) => schedule(fn, delay, false, false, args),
        setInterval: (fn, delay, ...args) => schedule(fn, delay, true, false, args),
        requestAnimationFrame: fn => schedule(fn, 16, false, true, []),
        cancelAnimationFrame: cancelTimer, clearTimeout: cancelTimer, clearInterval: cancelTimer,
        queueMicrotask: fn => Promise.resolve().then(fn).catch(report),
        scrollTo: (x, y) => native('scroll', 0, Number(x?.top ?? y ?? 0)),
        scrollBy: (x, y) => win.scrollTo(0, win.scrollY + Number(x?.top ?? y ?? 0))
    });
    win.scroll = win.scrollTo;
    for (const key of ['addEventListener', 'removeEventListener', 'dispatchEvent'])
        win[key] = EventTarget.prototype[key].bind(win);
    Object.defineProperties(win, {
        location: { get: () => location, set: value => location.assign(value) },
        innerWidth: { get: () => native('width') },
        innerHeight: { get: () => native('height') },
        scrollX: { get: () => 0 },
        scrollY: { get: () => native('top') },
        pageXOffset: { get: () => 0 },
        pageYOffset: { get: () => win.scrollY }
    });
    win.screen = { get width() { return win.innerWidth; }, get height() { return win.innerHeight; } };
    win.Image = function Image(width, height) {
        const el = document.createElement('img');
        if (width) el.setAttribute('width', width);
        if (height) el.setAttribute('height', height);
        return el;
    };
    if (!allowEval) {
        const blocked = function () { throw new TypeError('dynamic evaluation blocked by content policy'); };
        for (const fn of [Handler, async function () {}, function* () {}, async function* () {}])
            Object.defineProperty(Object.getPrototypeOf(fn), 'constructor', { value: blocked, configurable: false });
        win.eval = win.Function = blocked;
    }

    return function dispatch(type, id, data, x, y) {
        if (type === 'current') { currentScript = wrap(id); return false; }
        if (type === 'ready') {
            currentScript = null;
            readyState = 'interactive';
            document.dispatchEvent(new Event('readystatechange'));
            document.dispatchEvent(new Event('DOMContentLoaded', { bubbles: true }));
            readyState = 'complete';
            document.dispatchEvent(new Event('readystatechange'));
            document.body?.dispatchEvent(new Event('load'));
            win.dispatchEvent(new Event('load'));
            queueObservers();
            return false;
        }
        if (type === 'reply') {
            const p = requests.get(x);
            if (p) {
                requests.delete(x);
                if (y) p.resolve(new Response(data, { status: y, url: p.url }));
                else p.reject(new TypeError('network request failed'));
            }
            return false;
        }
        if (type === 'tick') { tick(x); return false; }
        if (type === 'visibility') {
            hidden = !!x;
            document.dispatchEvent(new Event('visibilitychange'));
            return false;
        }
        if (type === 'resize') for (const query of [...media]) query._check();
        if (type === 'layout' || type === 'resize' || type === 'scroll') queueObservers();
        if (type === 'layout') return false;
        if (type === 'resize' || type === 'hashchange') return !win.dispatchEvent(new Event(type));
        if (type === 'scroll') {
            document.dispatchEvent(new Event(type, { bubbles: true }));
            return false;
        }
        const target = wrap(id) || document.body || document;
        const init = { bubbles: true, cancelable: true };
        let event;
        if (type === 'keydown' || type === 'keyup') {
            const keyCode = data.length === 1 ? data.toUpperCase().charCodeAt(0) : ({
                Enter: 13, Escape: 27, Tab: 9, Backspace: 8, ArrowLeft: 37, ArrowUp: 38,
                ArrowRight: 39, ArrowDown: 40, Home: 36, End: 35, Delete: 46
            })[data] || 0;
            const code = /^[a-z]$/i.test(data) ? 'Key' + data.toUpperCase() :
                /^\d$/.test(data) ? 'Digit' + data : data === ' ' ? 'Space' : data;
            event = new KeyboardEvent(type, { ...init, key: data, code, keyCode, shiftKey: x, repeat: y });
        } else if (/^(?:mouse|pointer|click|dblclick)/.test(type)) {
            const flags = Number(data);
            event = new MouseEvent(type, {
                ...init, clientX: x, clientY: y, buttons: flags & 1, detail: type === 'dblclick' ? 2 : 1,
                ctrlKey: flags & 2, shiftKey: flags & 4, altKey: flags & 8
            });
        } else event = new Event(type, init);
        return !target.dispatchEvent(event);
    };
})
