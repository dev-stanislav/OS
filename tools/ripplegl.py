"""Launcher for optional WebGL, YouTube and local desktop integration.

One authenticated loopback connection per canvas. Frames use little-endian
lengths, a JSON list of GLES commands and an optional bounded byte upload.
All object names are local to one offscreen context. Only the explicitly
listed calls are available, and no client pointers cross the boundary.
"""

import ctypes as C
import json
import math
import os
import secrets
import socket
import socketserver
import struct
import subprocess
import sys
import threading
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

I, U, F, P, S = C.c_int, C.c_uint, C.c_float, C.c_void_p, C.c_char_p
END = 0x3038


def api(lib, name, result, *args):
    fn = getattr(lib, name)
    fn.argtypes = args
    fn.restype = result
    return fn


def attributes(*values):
    return (I * (len(values) + 1))(*values, END)


class Angle:
    def __init__(self, directory):
        self.path = Path(directory).resolve(strict=True)
        self.dll_path = os.add_dll_directory(str(self.path))
        self.gl = C.WinDLL(str(self.path / "libGLESv2.dll"))
        self.egl = egl = C.WinDLL(str(self.path / "libEGL.dll"))
        self.error = api(egl, "eglGetError", I)
        self.choose = api(egl, "eglChooseConfig", U, P, P, P, I, P)
        self.query = api(egl, "eglQueryString", S, P, I)
        self.create = api(egl, "eglCreateContext", P, P, P, P, P)
        self.pbuffer = api(egl, "eglCreatePbufferSurface", P, P, P, P)
        self.bind = api(egl, "eglMakeCurrent", U, P, P, P, P)
        self.free_surface = api(egl, "eglDestroySurface", U, P, P)
        self.free_context = api(egl, "eglDestroyContext", U, P, P)
        self.terminate = api(egl, "eglTerminate", U, P)
        self.string = api(self.gl, "glGetString", S, U)
        self.glerr = api(self.gl, "glGetError", U)
        platform = api(egl, "eglGetProcAddress", P, S)(b"eglGetPlatformDisplayEXT")
        if not platform:
            raise RuntimeError("ANGLE platform unavailable")
        get_display = C.WINFUNCTYPE(P, U, P, P)(platform)
        initialize = api(egl, "eglInitialize", U, P, P, P)
        for extra in ([], [0x3209, 0x320B]):
            attrs = attributes(0x3203, 0x3208, *extra)    # D3D11 hardware, then WARP
            self.display = get_display(0x3202, None, attrs)
            if self.display and initialize(self.display, None, None):
                break
        else:
            raise RuntimeError("EGL initialization failed")
        self.extensions = self.query(self.display, 0x3055).split()
        attrs = attributes(0x3033, 1, 0x3040, 4, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3025, 16, 0x3026, 8)
        self.config, count = P(), I()
        if not self.choose(self.display, attrs, C.byref(self.config), 1, C.byref(count)) or not count.value:
            raise RuntimeError("EGL pbuffer config unavailable")

        self.current = None
        self.operations = {}
        for name, signature in STATE.items():
            types = [TYPES[x] for x in signature]
            self.operations[name] = api(self.gl, "gl" + name[0].upper() + name[1:], None, *types)
        for name, (result, *args) in METHODS.items():
            api(self.gl, "gl" + name, result, *args)
        for width in range(1, 5):
            for suffix, kind in (("f", F), ("i", I)):
                api(self.gl, f"glUniform{width}{suffix}v", None, I, I, C.POINTER(kind))
            if width > 1:
                api(self.gl, f"glUniformMatrix{width}fv", None, I, I, C.c_ubyte, C.POINTER(F))

    def context(self):
        # GLES2, WebGL validation, initialized resources, no client arrays.
        attrs = attributes(0x3098, 2, 0x33AC, 1, 0x3453, 1, 0x3452, 0, 0x33AD, 0, 0x30BF, 1, 0x3483, 0)
        ctx = self.create(self.display, self.config, None, attrs)
        if not ctx:
            raise RuntimeError("EGL context error %x" % self.error())
        return ctx

    def surface(self, ctx, w, h):
        surf = self.pbuffer(self.display, self.config, attributes(0x3057, w, 0x3056, h))
        if not surf or not self.bind(self.display, surf, surf, ctx):
            if surf:
                self.free_surface(self.display, surf)
            raise RuntimeError("EGL surface error %x" % self.error())
        return surf


TYPES = {"f": F, "u": U, "i": I, "b": C.c_ubyte}
STATE = {
    "activeTexture": "u", "blendColor": "ffff", "blendEquation": "u", "blendEquationSeparate": "uu",
    "blendFunc": "uu", "blendFuncSeparate": "uuuu", "clear": "u", "clearColor": "ffff", "clearDepthf": "f",
    "clearStencil": "i", "colorMask": "bbbb", "cullFace": "u", "depthFunc": "u", "depthMask": "b", "depthRangef": "ff",
    "disable": "u", "enable": "u", "disableVertexAttribArray": "u", "enableVertexAttribArray": "u", "frontFace": "u",
    "hint": "uu", "lineWidth": "f", "polygonOffset": "ff", "sampleCoverage": "fb", "scissor": "iiii",
    "stencilFunc": "uiu", "stencilFuncSeparate": "uuiu", "stencilMask": "u", "stencilMaskSeparate": "uu",
    "stencilOp": "uuu", "stencilOpSeparate": "uuuu", "texParameteri": "uui", "texParameterf": "uuf",
    "viewport": "iiii", "vertexAttrib1f": "uf", "vertexAttrib2f": "uff", "vertexAttrib3f": "ufff",
    "vertexAttrib4f": "uffff", "flush": "", "finish": "",
}
METHODS = {
    "GetIntegerv": (None, U, P), "GetFloatv": (None, U, P), "GetShaderPrecisionFormat": (None, U, U, P, P),
    "ReadPixels": (None, I, I, I, I, U, U, P), "PixelStorei": (None, U, I),
    "CreateProgram": (U,), "CreateShader": (U, U), "DeleteShader": (None, U), "DeleteProgram": (None, U),
    "ShaderSource": (None, U, I, C.POINTER(S), P), "CompileShader": (None, U), "AttachShader": (None, U, U),
    "DetachShader": (None, U, U), "BindAttribLocation": (None, U, U, S), "LinkProgram": (None, U), "UseProgram": (None, U),
    "ValidateProgram": (None, U), "GetProgramiv": (None, U, U, P), "GetShaderiv": (None, U, U, P),
    "GetProgramInfoLog": (None, U, I, P, P), "GetShaderInfoLog": (None, U, I, P, P),
    "GetActiveAttrib": (None, U, U, I, P, P, P, P), "GetActiveUniform": (None, U, U, I, P, P, P, P),
    "GetUniformLocation": (I, U, S), "GetAttribLocation": (I, U, S),
    "GenBuffers": (None, I, P), "DeleteBuffers": (None, I, P), "BindBuffer": (None, U, U),
    "BufferData": (None, U, C.c_ssize_t, P, U), "BufferSubData": (None, U, C.c_ssize_t, C.c_ssize_t, P),
    "VertexAttribPointer": (None, U, I, U, C.c_ubyte, I, P),
    "DrawElements": (None, U, I, U, P), "DrawArrays": (None, U, I, I),
    "GenTextures": (None, I, P), "BindTexture": (None, U, U), "DeleteTextures": (None, I, P),
    "TexImage2D": (None, U, I, I, I, I, I, U, U, P), "GenerateMipmap": (None, U), "BindFramebuffer": (None, U, U),
}
ARRAY, ELEMENT, RGBA, BYTE = 0x8892, 0x8893, 0x1908, 0x1401
HEADER = struct.Struct("<II")
MAX_JSON, MAX_UPLOAD = 512 << 10, 4 << 20


def check(condition):
    if not condition:
        raise ValueError("invalid graphics command")


def integer(n, low=0, high=0x7fffffff):
    check(type(n) is int and low <= n <= high)
    return n


def scalar(n, kind):
    if kind == "f":
        check(type(n) in (float, int) and math.isfinite(n) and abs(n) <= 3.403e38)
        return n
    if kind == "b":
        check(type(n) in (int, bool))
        return int(bool(n))
    return integer(n, -2147483648 if kind == "i" else 0, 2147483647 if kind == "i" else 4294967295)


def name_bytes(value, limit=256):
    check(type(value) is str and len(value) <= limit and "\0" not in value)
    return value.encode("utf8")


class Canvas:
    def __init__(self, angle):
        self.angle, self.gl = angle, angle.gl
        self.surface = self.context = None
        self.buffers, self.textures, self.shaders, self.programs = {}, {}, {}, {}
        self.resources = {"buffer": self.buffers, "texture": self.textures, "shader": self.shaders, "program": self.programs}
        self.storage = {}
        self.error = 0
        self.width = self.height = 0
        self.draws = self.vertices = 0

    def close(self):
        a = self.angle
        if self.context:
            if a.current is self:
                a.bind(a.display, None, None, None)
                a.current = None
            if self.surface:
                a.free_surface(a.display, self.surface)
            a.free_context(a.display, self.context)
            self.context = self.surface = None

    def resize(self, w, h):
        w, h = integer(w, 1, 1600), integer(h, 1, 1200)
        check(w * h <= 1600 * 900)
        old, a = self.surface, self.angle
        self.surface = a.surface(self.context, w, h)
        a.current = self
        self.width, self.height = w, h
        if old:
            a.free_surface(a.display, old)

    def open(self, w, h):
        check(not self.context)
        self.context = self.angle.context()
        self.resize(w, h)
        extensions = self.angle.string(0x1f03).split()
        for required in (b"GL_ANGLE_webgl_compatibility", b"GL_ANGLE_robust_resource_initialization"):
            check(required in extensions)
        gl = self.gl
        gl.glPixelStorei(0x0d05, 1)
        gl.glPixelStorei(0x0cf5, 1)
        result = {}
        for param in (3379, 34076, 34921, 34930, 35660, 35661, 36347, 36348, 36349, *range(3410, 3416), 3386):
            values = (I * 4)()
            gl.glGetIntegerv(param, values)
            result[param] = list(values[:2]) if param == 3386 else values[0]
        for param in (33901, 33902):
            values = (F * 2)()
            gl.glGetFloatv(param, values)
            result[param] = list(values)
        result[3379] = min(2048, result[3379])
        result[34076] = min(1024, result[34076])
        for shader in (35632, 35633):
            for mode in range(36336, 36342):
                bounds, precision = (I * 2)(), I()
                gl.glGetShaderPrecisionFormat(shader, mode, bounds, C.byref(precision))
                result[f"{shader}/{mode}"] = [*bounds, precision.value]
        check(not self.angle.glerr())
        return result

    def object(self, kind, key, nullable=False):
        key = integer(key)
        if key == 0 and nullable:
            return 0
        return self.resources[kind][key]

    def create(self, kind, key, shader_type=0):
        table = self.resources[kind]
        check(integer(key, 1) not in table and len(table) < (128 if kind in ("shader", "program") else 512))
        if kind == "shader":
            check(shader_type in (0x8b30, 0x8b31))
            value = self.gl.glCreateShader(int(shader_type))
        elif kind == "program":
            value = self.gl.glCreateProgram()
        else:
            name = U()
            gen = self.gl.glGenBuffers if kind == "buffer" else self.gl.glGenTextures
            gen(1, C.byref(name))
            value = name.value
        check(value)
        table[key] = value

    def delete(self, kind, key):
        name = self.object(kind, key)
        if kind == "program":
            self.gl.glDeleteProgram(name)
        elif kind == "shader":
            self.gl.glDeleteShader(name)
        else:
            delete = self.gl.glDeleteBuffers if kind == "buffer" else self.gl.glDeleteTextures
            delete(1, C.byref(U(name)))
            self.storage = {k: v for k, v in self.storage.items() if k[:2] != (kind, name)}
        del self.resources[kind][key]

    def inspect(self, name, shader=False):
        gl = self.gl
        status = I()
        log = C.create_string_buffer(4096)
        if shader:
            gl.glGetShaderiv(name, 0x8b81, C.byref(status))
            gl.glGetShaderInfoLog(name, len(log), None, log)
        else:
            gl.glGetProgramiv(name, 0x8b82, C.byref(status))
            gl.glGetProgramInfoLog(name, len(log), None, log)
        result = {"ok": bool(status.value), "log": log.value.decode(errors="replace")}
        if shader or not status.value:
            return result
        for param, key, get, location in (
                (0x8b89, "attributes", gl.glGetActiveAttrib, gl.glGetAttribLocation),
                (0x8b86, "uniforms", gl.glGetActiveUniform, gl.glGetUniformLocation)):
            count = I()
            gl.glGetProgramiv(name, param, C.byref(count))
            entries = []
            for i in range(integer(count.value, 0, 2048)):
                text, size, typ = C.create_string_buffer(1024), I(), U()
                get(name, i, len(text), None, C.byref(size), C.byref(typ), text)
                entries.append([text.value.decode(), typ.value, size.value, location(name, text)])
            result[key] = entries
        return result

    def binding(self, target):
        param = {ARRAY: 0x8894, ELEMENT: 0x8895, 0x0de1: 0x8069, 0x8513: 0x8514}[integer(target)]
        name = I()
        self.gl.glGetIntegerv(param, C.byref(name))
        return integer(name.value, 1)

    def reserve(self, key, size):
        check(sum(self.storage.values()) - self.storage.get(key, 0) + size <= 32 << 20)
        self.storage[key] = size

    def upload(self, op, args, blob):
        target = integer(args[0])
        gl = self.gl
        if op == "texImage2D":
            _, level, fmt, w, h, border, channels, kind = args
            cube = 0x8515 <= target <= 0x851a
            check(cube or target == 0x0de1)
            name = self.binding(0x8513 if cube else target)
            limit = (1024 if cube else 2048) >> integer(level, 0, 11)
            size = integer(w, 0, limit) * integer(h, 0, limit)
            check(integer(border) == 0 and integer(kind) == BYTE and integer(fmt) == channels)
            size *= {6406: 1, 6407: 3, 6408: 4, 6409: 1, 6410: 2}[fmt]
            check(not blob or len(blob) == size)
            self.reserve(("texture", name, target, level), size)
            gl.glTexImage2D(target, level, fmt, w, h, 0, fmt, BYTE, blob or None)
        else:
            check(target in (ARRAY, ELEMENT))
            key = ("buffer", self.binding(target))
            if op == "bufferData":
                _, size, usage = args
                check(integer(usage) in (35040, 35044, 35048))
                check(integer(size, 0, MAX_UPLOAD) == len(blob) or not blob)
                self.reserve(key, size)
                gl.glBufferData(target, size, blob or None, usage)
            else:
                _, offset = args
                check(integer(offset) + len(blob) <= self.storage[key])
                gl.glBufferSubData(target, offset, len(blob), blob or None)

    def uniform(self, location, width, kind, values):
        width, location = integer(width, 1, 4), integer(location, -1)
        check(kind in ("i", "f", "m") and type(values) is list and len(values) <= 16384)
        matrix = kind == "m"
        check(not matrix or width > 1)
        components = width * width if matrix else width
        count = len(values) // components
        check(count * components == len(values))
        suffix = "i" if kind == "i" else "f"
        data = (TYPES[suffix] * len(values))(*(scalar(value, suffix) for value in values))
        if matrix:
            getattr(self.gl, f"glUniformMatrix{width}fv")(location, count, 0, data)
        else:
            getattr(self.gl, f"glUniform{width}{suffix}v")(location, count, data)

    def draw(self, op, args):
        mode = integer(args[0], 0, 6)
        self.draws += 1
        check(self.draws <= 2048)
        if op == "drawArrays":
            _, first, count = args
            check(integer(first) + integer(count) <= 2000000)
            self.gl.glDrawArrays(mode, first, count)
        else:
            _, count, kind, offset = args
            name = self.binding(ELEMENT)
            width = {BYTE: 1, 0x1403: 2}[integer(kind)]
            check(integer(offset) % width == 0 and offset + integer(count) * width <= self.storage["buffer", name])
            self.gl.glDrawElements(mode, count, kind, P(offset))
        self.vertices += count
        check(self.vertices <= 3000000)

    def process(self, commands, blob):
        if self.context and self.angle.current is not self:
            check(self.angle.bind(self.angle.display, self.surface, self.surface, self.context))
            self.angle.current = self
        for index, cmd in enumerate(commands):
            check(type(cmd) is list and type(cmd[0]) is str)
            last = index == len(commands) - 1
            result = self.command(cmd[0], cmd[1:], blob if last else b"")
            if result is None:
                continue
            check(last)
            detail, frame = result if type(result) is tuple else (result, b"")
            meta = json.dumps(detail, separators=(",", ":")).encode()
            check(len(meta) <= MAX_JSON)
            dims = detail if frame else (0, 0)
            return (struct.pack("<IIII", len(meta), len(frame), *dims) + meta + frame)

    def command(self, op, args, blob):
        gl, obj = self.gl, self.object
        if op == "open":
            return self.open(*args)
        check(self.context)
        if op in STATE:
            codes = STATE[op]
            check(len(args) == len(codes))
            self.angle.operations[op](*(scalar(n, kind) for n, kind in zip(args, codes)))
        elif op == "resize":
            self.resize(*args)
        elif op == "create":
            self.create(*args)
        elif op == "delete":
            self.delete(*args)
        elif op == "bindBuffer":
            gl.glBindBuffer(integer(args[0]), obj("buffer", args[1], True))
        elif op == "bindTexture":
            gl.glBindTexture(integer(args[0]), obj("texture", args[1], True))
        elif op == "bindFramebuffer":
            check(args == [0x8d40, 0])
            gl.glBindFramebuffer(0x8d40, 0)
        elif op == "generateMipmap":
            gl.glGenerateMipmap(integer(args[0]))
        elif op in ("bufferData", "bufferSubData", "texImage2D"):
            self.upload(op, args, blob)
        elif op == "vertexAttribPointer":
            index, size, typ, norm, stride, offset = args
            name = self.binding(ARRAY)
            check(integer(offset) <= self.storage["buffer", name])
            check(integer(typ) in (5120, 5121, 5122, 5123, 5126))
            gl.glVertexAttribPointer(integer(index), integer(size, 1, 4), typ, scalar(norm, "b"),
                                     integer(stride, 0, 255), P(offset))
        elif op in ("drawElements", "drawArrays"):
            self.draw(op, args)
        elif op == "shaderSource":
            shader, code = args
            data = name_bytes(code, 131072)
            gl.glShaderSource(obj("shader", shader), 1, C.byref(S(data)), None)
        elif op == "compileShader":
            gl.glCompileShader(obj("shader", args[0]))
        elif op == "shaderInfo":
            return self.inspect(obj("shader", args[0]), True)
        elif op == "attachShader":
            gl.glAttachShader(obj("program", args[0]), obj("shader", args[1]))
        elif op == "detachShader":
            gl.glDetachShader(obj("program", args[0]), obj("shader", args[1]))
        elif op == "bindAttribLocation":
            gl.glBindAttribLocation(obj("program", args[0]), integer(args[1]), name_bytes(args[2]))
        elif op == "linkProgram":
            program = obj("program", args[0])
            gl.glLinkProgram(program)
            return self.inspect(program)
        elif op == "uniformLocation":
            return gl.glGetUniformLocation(obj("program", args[0]), name_bytes(args[1]))
        elif op == "validateProgram":
            program, valid = obj("program", args[0]), I()
            gl.glValidateProgram(program)
            gl.glGetProgramiv(program, 0x8b83, C.byref(valid))
            return bool(valid.value)
        elif op == "useProgram":
            gl.glUseProgram(obj("program", args[0], True))
        elif op == "uniform":
            self.uniform(*args)
        elif op == "getError":
            value, self.error = self.error or self.angle.glerr(), 0
            return value
        elif op == "frame":
            check(len(args) == 1)
            return self.pixels(0, 0, self.width, self.height, display=True, opaque=integer(args[0], 0, 1))
        elif op == "readPixels":
            return self.pixels(*args)
        else:
            raise ValueError("unsupported command")
        err = self.angle.glerr()
        if err and not self.error:
            self.error = err

    def pixels(self, x, y, width, height, *, display=False, opaque=False):
        check(integer(x) + integer(width, 1) <= self.width and integer(y) + integer(height, 1) <= self.height)
        data = (C.c_ubyte * (width * height * 4))()
        self.gl.glReadPixels(x, y, width, height, RGBA, BYTE, data)
        check(not self.angle.glerr())
        self.draws = self.vertices = 0
        if display:
            # Convert once on the host using bulk byte operations. Explicit
            # WebGL readPixels must still return bottom-up RGBA to scripts.
            stride = width * 4
            view = memoryview(data).cast("B")
            data = bytearray().join(view[i:i + stride] for i in range(len(view) - stride, -1, -stride))
            data[0::4], data[2::4] = data[2::4], data[0::4]
            if opaque:
                data[3::4] = b"\xff" * (width * height)
        compressor = zlib.compressobj(1, wbits=-15)
        return [width, height], compressor.compress(data) + compressor.flush()


def read_exact(sock, size):
    data = bytearray(size)
    view = memoryview(data)
    while view:
        used = sock.recv_into(view)
        if not used:
            raise EOFError
        view = view[used:]
    return bytes(data)


class Graphics(socketserver.BaseRequestHandler):
    def handle(self):
        conn, owner = self.request, self.server
        canvas = None
        if not owner.slots.acquire(False):
            return
        with owner.lock:
            owner.clients.add(conn)
        try:
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            conn.settimeout(3)
            if not secrets.compare_digest(read_exact(conn, 36), owner.hello):
                return
            conn.settimeout(600)
            canvas = Canvas(owner.angle)
            while True:
                length, size = HEADER.unpack(read_exact(conn, HEADER.size))
                check(0 < length <= MAX_JSON and size <= MAX_UPLOAD)
                commands = json.loads(read_exact(conn, length))
                check(type(commands) is list and 1 <= len(commands) <= 4096)
                blob = read_exact(conn, size)
                response = owner.render.submit(canvas.process, commands, blob).result()
                if response:
                    conn.sendall(response)
        except (OSError, EOFError):
            pass
        except (ValueError, TypeError, KeyError, IndexError, OverflowError, RuntimeError, RecursionError, C.ArgumentError):
            if owner.debug:
                import traceback
                traceback.print_exc()
        finally:
            if canvas:
                owner.render.submit(canvas.close).result()
            with owner.lock:
                owner.clients.discard(conn)
            owner.slots.release()


class Driver(socketserver.ThreadingTCPServer):
    def __init__(self, directory, *, debug=False):
        # Keep D3D and EGL creation, use and destruction on one OS
        # thread even when navigation overlaps the previous connection.
        self.render = ThreadPoolExecutor(max_workers=1)
        try:
            self.angle = self.render.submit(Angle, directory).result()
        except Exception:
            self.render.shutdown()
            raise
        self.debug = debug
        self.lock = threading.Lock()
        self.slots = threading.BoundedSemaphore(4)
        self.clients = set()
        super().__init__(("127.0.0.1", 0), Graphics)
        key = secrets.token_hex(16)
        self.hello = b"RGL2" + key.encode("ascii")
        self.option = f"ripplegl={self.server_address[1]},{key}"
        self.thread = threading.Thread(target=self.serve_forever, args=(0.1,), daemon=True)
        self.thread.start()

    def stop(self):
        self.shutdown()
        self.thread.join()
        with self.lock:
            for client in self.clients:
                try:
                    client.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
        self.server_close()
        self.render.submit(self.angle.terminate, self.angle.display).result()
        self.render.shutdown()
        self.angle.dll_path.close()


VIDEO = Path(__file__).resolve().parents[1] / "build/rippleview/release/rippleview.exe"


class VideoDriver:
    """Keep the private WebView2 process alive only for the lifetime of QEMU."""
    def __init__(self, executable=VIDEO):
        key = secrets.token_hex(16)
        self.process = subprocess.Popen(
            [str(executable)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        # A missing runtime or failed startup must never hold up boot.
        watchdog = threading.Timer(6, self.process.kill)
        watchdog.daemon = True
        watchdog.start()
        try:
            self.process.stdin.write(key.encode("ascii"))
            self.process.stdin.flush()
            port = self.process.stdout.readline(8).strip()
            if not port.isdigit() or not 1024 <= int(port) <= 65535:
                raise RuntimeError("RippleView did not start")
            self.option = f"rippleview={int(port)},{key}"
        except BaseException:
            self.stop()
            raise
        finally:
            watchdog.cancel()

    def stop(self):
        try:
            self.process.stdin.close()
        except OSError:
            pass
        self.process.stdout.close()
        try:
            self.process.wait(timeout=11)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()


def launch(executable, options, graphics=True):
    directory = Path(executable).resolve(strict=True).parent
    helpers = []
    apps = None
    line = "root=auto console=ttyS0" if "-snapshot" in options else "root=auto"
    if not __package__:
        # Isolated Python (-I) does not put the script directory on sys.path.
        sys.path.insert(0, str(Path(__file__).resolve().parent))
    try:
        if graphics:
            try:
                helpers.append(Driver(directory))
            except (OSError, AttributeError, RuntimeError) as exc:
                print("Ripple 3D unavailable. Starting in standard mode.", exc, flush=True)
        if VIDEO.is_file():
            try:
                helpers.append(VideoDriver())
            except (OSError, RuntimeError) as exc:
                print("RippleView unavailable. YouTube will be disabled.", exc, flush=True)
        if os.name == "nt" and os.environ.get("MINIOS_HOST_APPS", "1") != "0":
            try:
                if __package__:
                    from .pcapps import AppDriver
                else:
                    from pcapps import AppDriver
                apps = AppDriver(read_only="-snapshot" in options or "none" in options)
                helpers.append(apps)
            except (ImportError, OSError, RuntimeError) as exc:
                print("PC apps unavailable.", exc, flush=True)
        if os.name == "nt" and os.environ.get("MINIOS_CODEX", "1") != "0":
            try:
                if __package__:
                    from . import codexconsole
                else:
                    import codexconsole
                emulator = directory / "qemu-system-x86_64.exe"
                if emulator.is_file() and codexconsole.available(codexconsole.KIT):
                    disposable = "-snapshot" in options
                    keep = codexconsole.linuxprofiles.active("codex", disposable)
                    helpers.append(codexconsole.ConsoleDriver(emulator, accelerated="whpx" in options,
                                                              disposable=disposable, persistent=keep))
            except (ImportError, OSError, RuntimeError, ValueError) as exc:
                print("Codex console unavailable.", exc, flush=True)
        if os.name == "nt" and os.environ.get("MINIOS_LINUX_APPS", "1") != "0":
            try:
                if __package__:
                    from . import desktopview
                else:
                    import desktopview
                emulator = directory / "qemu-system-x86_64.exe"
                if emulator.is_file() and desktopview.available(desktopview.KIT):
                    keep = desktopview.linuxprofiles.active("telegram", "-snapshot" in options)
                    helpers.append(desktopview.DesktopDriver(emulator, accelerated="whpx" in options, persistent=keep))
            except (ImportError, OSError, RuntimeError, ValueError) as exc:
                print("Linux desktop unavailable.", exc, flush=True)
        if (os.name == "nt" and os.environ.get("MINIOS_LINUX_APPS", "1") != "0"
                and os.environ.get("MINIOS_STEAM", "1") != "0"):
            try:
                if __package__:
                    from . import steamview
                else:
                    import steamview
                emulator = directory / "qemu-system-x86_64.exe"
                if emulator.is_file() and steamview.available(steamview.KIT):
                    helpers.append(steamview.SteamDriver(emulator, accelerated="whpx" in options,
                                                          disposable="-snapshot" in options))
            except (ImportError, OSError, RuntimeError, ValueError) as exc:
                print("Steam unavailable.", exc, flush=True)
        if (os.name == "nt" and os.environ.get("MINIOS_LINUX_APPS", "1") != "0"
                and os.environ.get("MINIOS_WINE", "1") != "0"):
            try:
                if __package__:
                    from . import wineview
                else:
                    import wineview
                emulator = directory / "qemu-system-x86_64.exe"
                if emulator.is_file() and wineview.ubuntukit.available(wineview.KIT):
                    helpers.append(wineview.WineDriver(emulator, accelerated="whpx" in options,
                                                        disposable="-snapshot" in options))
            except (ImportError, OSError, RuntimeError, ValueError) as exc:
                print("Wine unavailable.", exc, flush=True)
        for helper in helpers:
            line += " " + helper.option
        with subprocess.Popen([executable, *options, "-append", line]) as vm:
            if apps:
                apps.desktop.pid = vm.pid
            return vm.wait()
    finally:
        for helper in reversed(helpers):
            helper.stop()


if __name__ == "__main__":
    args = sys.argv[1:]
    graphics = args[:1] != ["--video-only"]
    if not graphics:
        args.pop(0)
    if not args:
        sys.exit("Run Start MiniOS.cmd to use this helper.")
    sys.exit(launch(args[0], args[1:], graphics))
