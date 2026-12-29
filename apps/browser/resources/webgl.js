// This file is inserted into the private platform closure only when the
// launcher has supplied an offscreen ANGLE endpoint. No host JS is run.
{
    const constants = {
        DEPTH_BUFFER_BIT: 256, STENCIL_BUFFER_BIT: 1024, COLOR_BUFFER_BIT: 16384,
        POINTS: 0, LINES: 1, LINE_LOOP: 2, LINE_STRIP: 3, TRIANGLES: 4, TRIANGLE_STRIP: 5, TRIANGLE_FAN: 6,
        ZERO: 0, ONE: 1, SRC_COLOR: 768, ONE_MINUS_SRC_COLOR: 769, SRC_ALPHA: 770, ONE_MINUS_SRC_ALPHA: 771,
        DST_ALPHA: 772, ONE_MINUS_DST_ALPHA: 773, DST_COLOR: 774, ONE_MINUS_DST_COLOR: 775, SRC_ALPHA_SATURATE: 776,
        FUNC_ADD: 32774, BLEND_EQUATION: 32777, BLEND_EQUATION_RGB: 32777, BLEND_EQUATION_ALPHA: 34877,
        FUNC_SUBTRACT: 32778, FUNC_REVERSE_SUBTRACT: 32779, BLEND_DST_RGB: 32968, BLEND_SRC_RGB: 32969,
        BLEND_DST_ALPHA: 32970, BLEND_SRC_ALPHA: 32971, CONSTANT_COLOR: 32769, ONE_MINUS_CONSTANT_COLOR: 32770,
        CONSTANT_ALPHA: 32771, ONE_MINUS_CONSTANT_ALPHA: 32772, BLEND_COLOR: 32773,
        ARRAY_BUFFER: 34962, ELEMENT_ARRAY_BUFFER: 34963, ARRAY_BUFFER_BINDING: 34964, ELEMENT_ARRAY_BUFFER_BINDING: 34965,
        STREAM_DRAW: 35040, STATIC_DRAW: 35044, DYNAMIC_DRAW: 35048, BUFFER_SIZE: 34660, BUFFER_USAGE: 34661,
        FRONT: 1028, BACK: 1029, FRONT_AND_BACK: 1032, CULL_FACE: 2884, BLEND: 3042, DITHER: 3024, STENCIL_TEST: 2960,
        DEPTH_TEST: 2929, SCISSOR_TEST: 3089, POLYGON_OFFSET_FILL: 32823, SAMPLE_ALPHA_TO_COVERAGE: 32926,
        SAMPLE_COVERAGE: 32928, NO_ERROR: 0, INVALID_ENUM: 1280, INVALID_VALUE: 1281, INVALID_OPERATION: 1282,
        OUT_OF_MEMORY: 1285, INVALID_FRAMEBUFFER_OPERATION: 1286, CONTEXT_LOST_WEBGL: 37442, CW: 2304, CCW: 2305,
        LINE_WIDTH: 2849, ALIASED_POINT_SIZE_RANGE: 33901, ALIASED_LINE_WIDTH_RANGE: 33902, CULL_FACE_MODE: 2885,
        FRONT_FACE: 2886, DEPTH_RANGE: 2928, DEPTH_WRITEMASK: 2930, DEPTH_CLEAR_VALUE: 2931, DEPTH_FUNC: 2932,
        STENCIL_CLEAR_VALUE: 2961, VIEWPORT: 2978, SCISSOR_BOX: 3088, COLOR_CLEAR_VALUE: 3106, COLOR_WRITEMASK: 3107,
        UNPACK_ALIGNMENT: 3317, PACK_ALIGNMENT: 3333, MAX_TEXTURE_SIZE: 3379, MAX_VIEWPORT_DIMS: 3386, SUBPIXEL_BITS: 3408,
        RED_BITS: 3410, GREEN_BITS: 3411, BLUE_BITS: 3412, ALPHA_BITS: 3413, DEPTH_BITS: 3414, STENCIL_BITS: 3415,
        COMPRESSED_TEXTURE_FORMATS: 34467, DONT_CARE: 4352, FASTEST: 4353, NICEST: 4354, GENERATE_MIPMAP_HINT: 33170,
        BYTE: 5120, UNSIGNED_BYTE: 5121, SHORT: 5122, UNSIGNED_SHORT: 5123, INT: 5124, UNSIGNED_INT: 5125, FLOAT: 5126,
        DEPTH_COMPONENT: 6402, ALPHA: 6406, RGB: 6407, RGBA: 6408, LUMINANCE: 6409, LUMINANCE_ALPHA: 6410,
        UNSIGNED_SHORT_4_4_4_4: 32819, UNSIGNED_SHORT_5_5_5_1: 32820, UNSIGNED_SHORT_5_6_5: 33635,
        FRAGMENT_SHADER: 35632, VERTEX_SHADER: 35633, MAX_VERTEX_ATTRIBS: 34921, MAX_VERTEX_UNIFORM_VECTORS: 36347,
        MAX_VARYING_VECTORS: 36348, MAX_COMBINED_TEXTURE_IMAGE_UNITS: 35661, MAX_VERTEX_TEXTURE_IMAGE_UNITS: 35660,
        MAX_TEXTURE_IMAGE_UNITS: 34930, MAX_FRAGMENT_UNIFORM_VECTORS: 36349, SHADER_TYPE: 35663, DELETE_STATUS: 35712,
        COMPILE_STATUS: 35713, LINK_STATUS: 35714, VALIDATE_STATUS: 35715, ATTACHED_SHADERS: 35717,
        ACTIVE_UNIFORMS: 35718, ACTIVE_ATTRIBUTES: 35721, SHADING_LANGUAGE_VERSION: 35724, CURRENT_PROGRAM: 35725,
        NEVER: 512, LESS: 513, EQUAL: 514, LEQUAL: 515, GREATER: 516, NOTEQUAL: 517, GEQUAL: 518, ALWAYS: 519,
        KEEP: 7680, REPLACE: 7681, INCR: 7682, DECR: 7683, INVERT: 5386, INCR_WRAP: 34055, DECR_WRAP: 34056,
        VENDOR: 7936, RENDERER: 7937, VERSION: 7938, NEAREST: 9728, LINEAR: 9729, NEAREST_MIPMAP_NEAREST: 9984,
        LINEAR_MIPMAP_NEAREST: 9985, NEAREST_MIPMAP_LINEAR: 9986, LINEAR_MIPMAP_LINEAR: 9987,
        TEXTURE_MAG_FILTER: 10240, TEXTURE_MIN_FILTER: 10241, TEXTURE_WRAP_S: 10242, TEXTURE_WRAP_T: 10243,
        TEXTURE_2D: 3553, TEXTURE: 5890, TEXTURE_BINDING_2D: 32873, TEXTURE_CUBE_MAP: 34067,
        TEXTURE_BINDING_CUBE_MAP: 34068, TEXTURE_CUBE_MAP_POSITIVE_X: 34069, TEXTURE_CUBE_MAP_NEGATIVE_X: 34070,
        TEXTURE_CUBE_MAP_POSITIVE_Y: 34071, TEXTURE_CUBE_MAP_NEGATIVE_Y: 34072, TEXTURE_CUBE_MAP_POSITIVE_Z: 34073,
        TEXTURE_CUBE_MAP_NEGATIVE_Z: 34074, MAX_CUBE_MAP_TEXTURE_SIZE: 34076, ACTIVE_TEXTURE: 34016,
        REPEAT: 10497, CLAMP_TO_EDGE: 33071, MIRRORED_REPEAT: 33648, FLOAT_VEC2: 35664, FLOAT_VEC3: 35665,
        FLOAT_VEC4: 35666, INT_VEC2: 35667, INT_VEC3: 35668, INT_VEC4: 35669, BOOL: 35670, BOOL_VEC2: 35671,
        BOOL_VEC3: 35672, BOOL_VEC4: 35673, FLOAT_MAT2: 35674, FLOAT_MAT3: 35675, FLOAT_MAT4: 35676,
        SAMPLER_2D: 35678, SAMPLER_CUBE: 35680, LOW_FLOAT: 36336, MEDIUM_FLOAT: 36337, HIGH_FLOAT: 36338,
        LOW_INT: 36339, MEDIUM_INT: 36340, HIGH_INT: 36341, FRAMEBUFFER: 36160, RENDERBUFFER: 36161,
        FRAMEBUFFER_BINDING: 36006, RENDERBUFFER_BINDING: 36007, FRAMEBUFFER_COMPLETE: 36053,
        MAX_RENDERBUFFER_SIZE: 34024, COLOR_ATTACHMENT0: 36064, DEPTH_ATTACHMENT: 36096, STENCIL_ATTACHMENT: 36128,
        UNPACK_FLIP_Y_WEBGL: 37440, UNPACK_PREMULTIPLY_ALPHA_WEBGL: 37441, UNPACK_COLORSPACE_CONVERSION_WEBGL: 37443,
        BROWSER_DEFAULT_WEBGL: 37444
    };
    for (let i = 0; i < 32; i++) constants['TEXTURE' + i] = 33984 + i;

    class WebGLBuffer {}
    class WebGLProgram {}
    class WebGLShader {}
    class WebGLTexture {}
    class WebGLUniformLocation {}
    class WebGLActiveInfo {}
    class WebGLShaderPrecisionFormat {}
    const records = new WeakMap(), drivers = new WeakMap();
    const arrayBuffer = view => {
        if (view instanceof ArrayBuffer) return view;
        if (!ArrayBuffer.isView(view)) throw new TypeError('Expected ArrayBuffer or typed array');
        const { buffer, byteLength, byteOffset } = view;
        return byteLength === buffer.byteLength ? buffer : buffer.slice(byteOffset, byteOffset + byteLength);
    };

    class Driver {
        constructor(canvas, attrs, width, height, caps) {
            Object.assign(this, { canvas, attrs, width, height, caps, serial: 0, queue: [], error: 0, lost: false });
            this.enabled = new Set([3024]);
            this.bound = new Map();
            this.params = {
                2849: 1, 2885: 1029, 2886: 2305, 2928: [0, 1], 2930: true, 2931: 1, 2932: 513,
                2978: [0, 0, width, height], 3088: [0, 0, width, height], 3106: [0, 0, 0, 0],
                3107: [true, true, true, true], 3317: 4, 3333: 4, 34016: 33984, 37440: false, 37441: false,
                37443: 37444, 7936: 'MiniOS', 7937: 'ANGLE', 7938: 'WebGL 1.0 (ANGLE)',
                35724: 'WebGL GLSL ES 1.0', 35725: null, 34964: null, 34965: null, 36006: null, 36007: null, ...caps
            };
        }
        fail(code = 1282) { if (!this.error) this.error = code; }
        call(op, ...args) {
            if (this.lost) return;
            if (this.queue.length >= 128) this.send();
            // A draw/flush immediately following call() must still have
            // its final command, including at the batch boundary.
            if (!this.lost) this.queue.push([op, ...args]);
        }
        send(type = 'queue', blob) {
            if (this.lost) return null;
            const list = this.queue;
            this.queue = [];
            const result = native('gl', idOf(this.canvas), type, JSON.stringify(list), blob);
            if (result == null) {
                this.lost = true;
                this.fail(37442);
                this.canvas.dispatchEvent(new Event('webglcontextlost', { cancelable: true }));
            }
            return type === 'query' && result != null ? JSON.parse(result) : result;
        }
        query(...cmd) {
            this.queue.push(cmd);
            return this.send('query');
        }
        make(kind, object, type = 0) {
            const key = ++this.serial;
            this.call('create', kind, key, type);
            records.set(object, { driver: this, key, kind, type, attached: new Set() });
            return object;
        }
        item(object, kind) {
            const data = records.get(object);
            if (!data || data.driver !== this || data.kind !== kind) throw new TypeError('Invalid WebGL ' + kind);
            return data;
        }
        key(object, kind) { return object == null ? 0 : this.item(object, kind).key; }
        info(shader) {
            const data = this.item(shader, 'shader');
            if (data.key && !data.info) data.info = this.query('shaderInfo', data.key);
            return data.info;
        }
        active(program, index, kind) {
            const value = this.item(program, 'program').info?.[kind]?.[index];
            if (!value) return null;
            const [name, type, size] = value;
            return Object.assign(new WebGLActiveInfo(), { name, type, size });
        }
        uniform(location, width, kind, values) {
            if (location == null) return;
            const entry = this.item(location, 'location');
            if (entry.program !== this.params[35725] || values.length > 16384) return this.fail();
            const numbers = Array.from(values, value => kind === 'i' ? value | 0 : Number.isFinite(+value) ? +value : 0);
            this.call('uniform', entry.key, width, kind, numbers);
        }
    }

    const sizes = canvas => {
        const w = Math.max(1, canvas.width | 0), h = Math.max(1, canvas.height | 0);
        const scale = Math.min(1, 1600 / w, 1200 / h, Math.sqrt(1440000 / (w * h)));
        return [Math.max(1, Math.floor(w * scale)), Math.max(1, Math.floor(h * scale))];
    };
    class WebGLRenderingContext {
        constructor(driver) {
            if (!(driver instanceof Driver)) throw new TypeError('Illegal constructor');
            drivers.set(this, driver);
        }
        get canvas() { return drivers.get(this).canvas; }
        get drawingBufferWidth() { return drivers.get(this).width; }
        get drawingBufferHeight() { return drivers.get(this).height; }
        _reset() {
            const d = drivers.get(this);
            [d.width, d.height] = sizes(d.canvas);
            d.call('resize', d.width, d.height);
            d.send('draw');
        }
        isContextLost() {
            const d = drivers.get(this);
            return d.lost || !native('gl', idOf(d.canvas), 'state');
        }
        getContextAttributes() { return { ...drivers.get(this).attrs }; }
        getSupportedExtensions() { return []; }
        getExtension(name) { return null; }
        getParameter(p) {
            const d = drivers.get(this), value = d.params[p];
            if (p === 34467) return new Uint32Array();
            if ([33901, 33902, 3106, 2928].includes(p)) return new Float32Array(value);
            if ([2978, 3088, 3386].includes(p)) return new Int32Array(value);
            if ([32873, 34068].includes(p)) return d.bound.get(d.params[34016] + '/' + p) || null;
            if (value !== undefined) return Array.isArray(value) ? value.slice() : value;
            if ([3042, 2884, 2929, 3024, 32823, 32926, 32928, 3089, 2960].includes(p)) return this.isEnabled(p);
            d.fail(1280);
            return null;
        }
        getShaderPrecisionFormat(shader, precisionType) {
            const value = drivers.get(this).caps[shader + '/' + precisionType];
            if (!value) return null;
            const [rangeMin, rangeMax, precision] = value;
            return Object.assign(new WebGLShaderPrecisionFormat(), { rangeMin, rangeMax, precision });
        }
        getError() {
            const d = drivers.get(this), error = d.error;
            d.error = 0;
            return error || (!d.lost ? d.query('getError') : 0);
        }
        isEnabled(param) { return drivers.get(this).enabled.has(param); }
        createProgram() { return drivers.get(this).make('program', new WebGLProgram()); }
        createShader(type) {
            if (type !== 35632 && type !== 35633) { drivers.get(this).fail(1280); return null; }
            return drivers.get(this).make('shader', new WebGLShader(), type);
        }
        shaderSource(shader, value) {
            const d = drivers.get(this), item = d.item(shader, 'shader');
            item.source = String(value);
            if (item.source.length > 131072 || item.source.includes('\0')) return d.fail(1281);
            d.call('shaderSource', item.key, item.source);
        }
        getShaderSource(shader) { return drivers.get(this).item(shader, 'shader').source || ''; }
        compileShader(shader) {
            const d = drivers.get(this), item = d.item(shader, 'shader');
            item.info = null;
            d.call('compileShader', item.key);
        }
        getShaderInfoLog(shader) { return drivers.get(this).info(shader)?.log || ''; }
        getShaderParameter(shader, p) {
            const d = drivers.get(this), item = d.item(shader, 'shader');
            if (p === 35712) return !item.key;
            if (p === 35663) return item.type;
            if (p === 35713) return !!d.info(shader)?.ok;
            return null;
        }
        attachShader(program, shader) {
            const d = drivers.get(this), item = d.item(program, 'program');
            item.attached.add(shader);
            d.call('attachShader', item.key, d.key(shader, 'shader'));
        }
        detachShader(program, shader) {
            const d = drivers.get(this), item = d.item(program, 'program');
            item.attached.delete(shader);
            d.call('detachShader', item.key, d.key(shader, 'shader'));
        }
        getAttachedShaders(program) { return [...drivers.get(this).item(program, 'program').attached]; }
        bindAttribLocation(program, index, name) {
            const d = drivers.get(this);
            d.call('bindAttribLocation', d.key(program, 'program'), index, String(name));
        }
        linkProgram(program) {
            const d = drivers.get(this), item = d.item(program, 'program');
            item.info = d.query('linkProgram', item.key) || {};
            item.locations = new Map();
            item.valid = false;
        }
        validateProgram(program) {
            const d = drivers.get(this), item = d.item(program, 'program');
            item.valid = d.query('validateProgram', item.key);
        }
        getProgramParameter(program, p) {
            const item = drivers.get(this).item(program, 'program');
            if (p === 35712) return !item.key;
            if (p === 35714) return !!item.info?.ok;
            if (p === 35715) return !!item.valid;
            if (p === 35717) return item.attached.size;
            if (p === 35718) return item.info?.uniforms?.length || 0;
            if (p === 35721) return item.info?.attributes?.length || 0;
            return null;
        }
        getProgramInfoLog(program) { return drivers.get(this).item(program, 'program').info?.log || ''; }
        useProgram(program) {
            const d = drivers.get(this);
            d.params[35725] = program;
            d.call('useProgram', d.key(program, 'program'));
        }
        getActiveAttrib(program, index) { return drivers.get(this).active(program, index, 'attributes'); }
        getActiveUniform(program, index) { return drivers.get(this).active(program, index, 'uniforms'); }
        getAttribLocation(program, name) {
            const data = drivers.get(this).item(program, 'program').info;
            return data?.attributes?.find(row => row[0] === name)?.[3] ?? -1;
        }
        getUniformLocation(program, name) {
            const d = drivers.get(this), item = d.item(program, 'program');
            if (!item.info?.ok) return null;
            if (!item.locations.has(name)) {
                const row = item.info.uniforms.find(row => row[0] === name || row[0] === name + '[0]');
                const key = row ? row[3] : /\[\d+\]/.test(name) ? d.query('uniformLocation', item.key, name) : -1;
                const location = key != null && key >= 0 ? new WebGLUniformLocation() : null;
                if (location) records.set(location, { driver: d, key, kind: 'location', program });
                item.locations.set(name, location);
            }
            return item.locations.get(name);
        }
        createBuffer() { return drivers.get(this).make('buffer', new WebGLBuffer()); }
        bindBuffer(target, buffer) {
            const d = drivers.get(this);
            if (target !== 34962 && target !== 34963) return d.fail(1280);
            d.params[target + 2] = buffer;
            d.call('bindBuffer', target, d.key(buffer, 'buffer'));
        }
        bufferData(target, value, usage) {
            const d = drivers.get(this), bound = d.params[target + 2];
            if (!bound) return d.fail();
            const blob = typeof value === 'number' ? undefined : arrayBuffer(value);
            const size = blob ? blob.byteLength : value;
            if (!Number.isInteger(size) || size < 0 || size > 4194304) return d.fail(1281);
            if (![35040, 35044, 35048].includes(usage)) return d.fail(1280);
            Object.assign(d.item(bound, 'buffer'), { size, usage });
            d.queue.push(['bufferData', target, size, usage]);
            d.send('queue', blob);
        }
        bufferSubData(target, offset, view) {
            const d = drivers.get(this), bound = d.params[target + 2];
            if (!bound) return d.fail();
            const blob = arrayBuffer(view);
            if (offset < 0 || offset + blob.byteLength > (d.item(bound, 'buffer').size || 0)) return d.fail(1281);
            d.queue.push(['bufferSubData', target, offset]);
            d.send('queue', blob);
        }
        getBufferParameter(target, param) {
            const d = drivers.get(this), bound = d.params[target + 2];
            if (!bound) return null;
            const item = d.item(bound, 'buffer');
            return param === 34660 ? item.size || 0 : param === 34661 ? item.usage || 35044 : null;
        }
        createTexture() { return drivers.get(this).make('texture', new WebGLTexture()); }
        bindTexture(target, texture) {
            const d = drivers.get(this);
            if (target !== 3553 && target !== 34067) return d.fail(1280);
            d.bound.set(d.params[34016] + '/' + (target === 3553 ? 32873 : 34068), texture);
            d.call('bindTexture', target, d.key(texture, 'texture'));
        }
        pixelStorei(param, n) {
            const d = drivers.get(this);
            if (param === 3317 || param === 3333) {
                if (![1, 2, 4, 8].includes(n)) return d.fail(1281);
            } else if (param === 37440 || param === 37441) n = !!n;
            else if (param !== 37443) return d.fail(1280);
            d.params[param] = n;
        }
        texImage2D(target, level, format, w, h, border, channels, type, view) {
            const d = drivers.get(this);
            if (arguments.length === 6) {
                view = border;
                type = h;
                channels = w;
                border = 0;
                w = view.width;
                h = view.height;
                view = view.data ?? view.getContext?.('2d')?.getImageData(0, 0, w, h)?.data;
                if (!view) return d.fail();
            }
            const count = { 6406: 1, 6407: 3, 6408: 4, 6409: 1, 6410: 2 }[format];
            if (!count || channels !== format || type !== 5121 || border !== 0) return d.fail(1280);
            const limit = (target === 3553 ? 2048 : 1024) >> level;
            if (w < 0 || w > limit || h < 0 || h > limit || level < 0 || level > 11) return d.fail(1281);
            let blob;
            if (view != null) {
                blob = arrayBuffer(view);
                const row = w * count, alignment = d.params[3317];
                const stride = Math.ceil(row / alignment) * alignment;
                if (blob.byteLength < (h - 1) * stride + row || row * h > 4194304) return d.fail();
                if (blob.byteLength !== row * h || d.params[37440] || d.params[37441]) {
                    const pixels = new Uint8Array(row * h), src = new Uint8Array(blob);
                    for (let y = 0; y < h; y++) {
                        const start = (d.params[37440] ? h - y - 1 : y) * stride;
                        pixels.set(src.subarray(start, start + row), y * row);
                    }
                    if (d.params[37441] && count === 4)
                        for (let i = 0; i < pixels.length; i += 4)
                            for (let j = 0; j < 3; j++) pixels[i + j] *= pixels[i + 3] / 255;
                    blob = pixels.buffer;
                }
            }
            d.queue.push(['texImage2D', target, level, format, w, h, border, channels, type]);
            d.send('queue', blob);
        }
        bindFramebuffer(target, value) {
            const d = drivers.get(this);
            if (target !== 36160 || value !== null) return d.fail();
            d.call('bindFramebuffer', target, 0);
        }
        checkFramebufferStatus(target) { return target === 36160 ? 36053 : 0; }
        vertexAttribPointer(index, size, type, norm, stride, offset) {
            const d = drivers.get(this);
            if (!d.params[34964]) return d.fail();
            if (size < 1 || size > 4 || stride < 0 || stride > 255 || offset < 0) return d.fail(1281);
            d.call('vertexAttribPointer', index, size, type, !!norm, stride, offset);
        }
        drawElements(mode, count, type, offset) {
            const d = drivers.get(this);
            if (!d.params[34965]) return d.fail();
            if (type !== 5121 && type !== 5123) return d.fail(1280);
            if (mode < 0 || mode > 6 || count < 0 || offset < 0) return d.fail(1281);
            if (offset + count * (type === 5121 ? 1 : 2) > this.getBufferParameter(34963, 34660)) return d.fail();
            d.queue.push(['drawElements', mode, count, type, offset]);
            d.send('draw');
        }
        drawArrays(mode, first, count) {
            const d = drivers.get(this);
            if (mode < 0 || mode > 6 || count < 0 || first < 0) return d.fail(1281);
            d.queue.push(['drawArrays', mode, first, count]);
            d.send('draw');
        }
        clear(bits) {
            const d = drivers.get(this);
            d.queue.push(['clear', bits]);
            d.send('draw');
        }
        readPixels(x, y, w, h, format, type, pixels) {
            const d = drivers.get(this);
            if (format !== 6408 || type !== 5121 || !(pixels instanceof Uint8Array)) return d.fail();
            if (w === 0 || h === 0) return;
            if (x < 0 || y < 0 || w < 0 || h < 0 || x + w > d.width || y + h > d.height) return d.fail(1281);
            if (pixels.byteLength < w * h * 4) return d.fail();
            d.queue.push(['readPixels', x, y, w, h]);
            const data = d.send('pixels');
            if (data) pixels.set(new Uint8Array(data));
        }
    }
    const proto = WebGLRenderingContext.prototype;
    for (const [key, value] of Object.entries(constants)) {
        Object.defineProperty(proto, key, { value, enumerable: true });
        Object.defineProperty(WebGLRenderingContext, key, { value, enumerable: true });
    }
    for (const kind of ['buffer', 'texture', 'shader', 'program']) {
        const suffix = kind[0].toUpperCase() + kind.slice(1);
        proto['is' + suffix] = function(obj) {
            const item = records.get(obj);
            return !!item && item.driver === drivers.get(this) && item.kind === kind && !!item.key;
        };
        proto['delete' + suffix] = function(obj) {
            if (!this['is' + suffix](obj)) return;
            const d = drivers.get(this), item = d.item(obj, kind);
            d.call('delete', kind, item.key);
            item.key = 0;
            if (kind === 'buffer') for (const p of [34964, 34965]) if (d.params[p] === obj) d.params[p] = null;
            if (kind === 'texture') for (const [key, entry] of d.bound) if (entry === obj) d.bound.delete(key);
        };
    }
    for (let n = 1; n <= 4; n++) {
        for (const kind of ['f', 'i']) {
            proto['uniform' + n + kind] = function(loc, ...values) { drivers.get(this).uniform(loc, n, kind, values); };
            proto['uniform' + n + kind + 'v'] = function(loc, values) { drivers.get(this).uniform(loc, n, kind, values); };
        }
        if (n > 1) proto['uniformMatrix' + n + 'fv'] = function(loc, transpose, values) {
            const d = drivers.get(this);
            if (transpose) return d.fail(1281);
            d.uniform(loc, n, 'm', values);
        };
        proto['vertexAttrib' + n + 'fv'] = function(index, v) { this['vertexAttrib' + n + 'f'](index, ...v); };
    }
    const parameters = { activeTexture: 34016, clearColor: 3106, clearDepth: 2931, colorMask: 3107, cullFace: 2885,
        depthFunc: 2932, depthRange: 2928, depthMask: 2930, frontFace: 2886, lineWidth: 2849, viewport: 2978, scissor: 3088 };
    const methods = 'activeTexture blendColor blendEquation blendEquationSeparate blendFunc blendFuncSeparate clearColor ' +
        'clearDepth clearStencil colorMask cullFace depthFunc depthMask depthRange disable enable disableVertexAttribArray ' +
        'enableVertexAttribArray frontFace hint lineWidth polygonOffset sampleCoverage scissor stencilFunc stencilFuncSeparate ' +
        'stencilMask stencilMaskSeparate stencilOp stencilOpSeparate texParameteri texParameterf viewport generateMipmap ' +
        'vertexAttrib1f vertexAttrib2f vertexAttrib3f vertexAttrib4f flush finish';
    for (const key of methods.split(' ')) proto[key] = function(...args) {
        const d = drivers.get(this);
        if (key === 'disable') d.enabled.delete(args[0]);
        if (key === 'enable') d.enabled.add(args[0]);
        if (parameters[key]) d.params[parameters[key]] = args.length === 1 ? args[0] : args;
        if (key === 'viewport' || key === 'scissor') args = args.map(x => x | 0);
        d.call(key === 'clearDepth' || key === 'depthRange' ? key + 'f' : key, ...args);
        if (key === 'flush' || key === 'finish') d.send('draw');
    };
    Object.assign(win, { WebGLRenderingContext, WebGLBuffer, WebGLProgram, WebGLShader, WebGLTexture,
        WebGLUniformLocation, WebGLActiveInfo, WebGLShaderPrecisionFormat });
    openWebGL = (canvas, options) => {
        const [w, h] = sizes(canvas);
        const attrs = { alpha: options?.alpha !== false, antialias: false, depth: true, stencil: true,
            premultipliedAlpha: options?.premultipliedAlpha !== false, preserveDrawingBuffer: true };
        const mode = !attrs.alpha ? 'opaque' : attrs.premultipliedAlpha ? 'open' : 'straight';
        const caps = native('gl', idOf(canvas), mode, JSON.stringify([['open', w, h]]));
        if (!caps) return null;
        return new WebGLRenderingContext(new Driver(canvas, attrs, w, h, JSON.parse(caps)));
    };
}
