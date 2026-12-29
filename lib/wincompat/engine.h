#pragma once
#include <wincompat/runtime.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace wincompat
{
using Word = uint64_t;
using Byte = uint8_t;
using std::string_view;
constexpr Word MiB = 1024 * 1024;
constexpr unsigned MaxFile = 32 * MiB;
constexpr unsigned MaxImage = 48 * MiB;
constexpr unsigned MaxOutput = 256 * 1024;
constexpr unsigned MaxImports = 4096;
constexpr unsigned DisplayMethods = 49;
constexpr unsigned MaxString = 32768;
constexpr unsigned MaxControls = 128;
constexpr unsigned MaxDraw = 2048;
constexpr unsigned MaxMessages = 256;
constexpr unsigned StackBytes = 2 * MiB;
constexpr unsigned HeapBytes = 12 * MiB;
constexpr uint64_t MaxWork = 50000000;

enum Register { AX, CX, DX, BX, SP, BP, SI, DI, R8, R9, R10, R11, R12, R13, R14, R15 };
enum Flag { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, DF = 1024, OF = 2048 };
constexpr Word mask(unsigned bits) { return bits == 64 ? ~Word(0) : (Word(1) << bits) - 1; }
constexpr Word sign(unsigned bits) { return Word(1) << (bits - 1); }
constexpr Word extend(Word value, unsigned bits)
{
    const Word b = sign(bits);
    return ((value & mask(bits)) ^ b) - b;
}
constexpr int32_t signed32(Word v) { return int32_t(uint32_t(v)); }

struct Vec128 {
    Word lo = 0, hi = 0;
};
struct Cpu {
    Word ip = 0, r[16] = {};
    unsigned flags = 2;
    Vec128 xmm[16] = {};
    double fp[8] = {};
    unsigned fpTop = 0;
    unsigned fpFlags = 0, fpControl = 0x37f;
    bool test(unsigned bit) const { return flags & bit; }
    void set(unsigned bit, bool value) { flags = value ? flags | bit : flags & ~bit; }
};

struct Area {
    Word base = 0;
    unsigned size = 0;
    Byte* data = nullptr;
    Area() = default;
    Area(const Area&) = delete;
    Area& operator=(const Area&) = delete;
    ~Area() { free(data); }
    bool create(Word address, unsigned length)
    {
        base = address;
        size = length;
        data = static_cast<Byte*>(calloc(1, size));
        return data != nullptr;
    }
    bool contains(Word addr, Word n = 1) const
    {
        return addr >= base && n <= size && addr - base <= size - n;
    }
};

struct Message {
    Word target = 0;
    uint32_t id = 0;
    Word w = 0, l = 0;
};

struct Timer {
    Word id = 0, procedure = 0;
    uint32_t period = 0;
    uint64_t next = 0;
};

struct Import {
    string library, name;
    bool crt = false;
};

struct Allocation {
    unsigned offset = 0, size = 0;
    bool free = false;
};

struct CallChain {
    vector<Word> entries;
    bool stopOnError = false, finish = false;
    uint32_t exitStatus = 0;
};

struct Callback {
    Cpu saved;
    bool keepResult = false;
    CallChain chain;
};

struct MergeSort {
    Word gate = 0, base = 0, compare = 0;
    size_t depth = 0;
    unsigned n = 0, size = 0, width = 1, start = 0, i = 0, j = 0, pos = 0;
    vector<unsigned> order, merged;
    bool waiting = false;
};

struct FontObject {
    bool brush = false;
    uint32_t color = 0;
    int width = 1;
    int size = 0;
    bool bold = false;
};

struct DrawingContext {
    bool used = false;
    int x = 0, y = 0;
    Word pen = 0x507, brush = 0x500, bitmap = 0;
    Word font = 0x50d;
    int left = 0, top = 0, right = 4096, bottom = 4096;
    uint32_t textColor = 0xff101010, bgColor = 0xffffffff;
    unsigned align = 0, backgroundMode = 2, stretchMode = 1;
};

struct BitmapFormat {
    int width = 0, height = 0, stride = 0, depth = 0;
    bool topDown = true, rgb565 = false;
    unsigned colors = 0;
    uint32_t palette[256] = {};
    bool layout(int w, int h, int bits, int alignment = 4);
    bool parse(const Byte* header, size_t length, unsigned& infoBytes);
    unsigned bytes() const { return stride * height; }
};

struct Bitmap {
    BitmapFormat format;
    Word address = 0;
    bool section = false, surface = false;
    vector<Drawing> labels;
};

struct DisplayObject {
    enum Kind { Device, Surface, Palette, Clipper } kind = Device;
    unsigned version = 1, refs = 0, flags = 0, serial = 1;
    Word handle = 0, owner = 0, attached = 0, palette = 0, clipper = 0;
    Word bitmap = 0, dc = 0, window = 0;
    bool locked = false, keyed = false;
    uint32_t low = 0, high = 0;
    vector<uint32_t> colors;
};

struct DisplayState {
    Word table = 0, primary = 0, window = 0;
    bool fullscreen = false;
    int width = 0, height = 0, depth = 32, previousW = 0, previousH = 0;
    vector<DisplayObject> objects;
};

struct Resource {
    Word handle = 0, address = 0;
    unsigned bytes = 0;
};

struct Modal {
    Word gate = 0, proc = 0, result = 0;
    size_t depth = 0;
    unsigned previous = 0;
    bool ending = false, destroyed = false;
};

constexpr unsigned MaxStorage = 32 * MiB;
constexpr unsigned MaxFiles = 512;
constexpr unsigned MaxHandles = 64;

string fileKey(string path, const string& current = {});
string fileParent(const string& path);
bool fileEqual(string_view a, string_view b);
struct OpenFile {
    unsigned file = MaxFiles, offset = 0;
    bool read = false, write = false, append = false, binary = true, end = false;
};

struct Process {
    State state = State::Empty;
    Program info;
    Cpu cpu;
    Area image, stack, heap, environment;
    vector<Byte> pages;
    enum Access { Read = 1, Write = 2, Execute = 4 };
    Word gate = 0, returned = 0;
    vector<Import> imports;
    vector<Allocation> blocks;
    unsigned usedHeap = 0;
    vector<Callback> callbacks;
    vector<MergeSort> sorts;
    Word secondParam = 0;
    CallChain pending;
    vector<Word> atExit;
    Word exceptionFilter = 0, invalidHandler = 0, mathHandler = 0;
    unsigned newMode = 0, appType = 0, localeMode = 2;
    Word commandA = 0, commandW = 0, argsA = 0, argsW = 0, argc = 0;
    Word tailA = 0, tailW = 0;
    Word envA = 0, envW = 0;
    Word mainHandle = 0;
    unsigned resourceRva = 0, resourceBytes = 0;
    vector<Resource> resources;
    Modal modal;
    Word tls[128] = {};
    bool occupied[128] = {true};
    uint64_t ticks = 0, start = 0, wake = 0, work = 0, total = 0;
    uint32_t status = 0, lastError = 0;
    bool started = false;
    string consoleTitle;
    vector<File> files;
    string currentDirectory;
    OpenFile handles[MaxHandles];
    bool modified = false;
    unsigned stored = 0;
    static constexpr Word Handle = 0x8000;
    uint32_t consoleInputMode = 7, consoleOutputMode = 3;
    unsigned codePage = 65001;
    unsigned randomSeed = 1;
    Word focus = Main;
    unsigned commonClasses = 0;
    unsigned menuItems = 0;
    unsigned moduleRefs[12] = {};
    unsigned nextTimer = 1;
    string error, output, input;
    bool eof = false;

    Dialog dialog;
    int answer = 0;
    Window window;
    static constexpr Word Main = 0x100, First = 0x200, DC = 0x400;
    Word procedure = 0;
    string className;
    Word classAtom = 0;
    Word createStruct = 0;
    Word userData = 0;
    unsigned mainStyle = 0;
    size_t destroying = 0;
    int messageX = 0, messageY = 0;
    Byte keys[256] = {};
    bool active = true;
    Word capture = 0;
    void pointerEvent(int x, int y, unsigned message);
    bool inputCall(string_view fn, Word& result, unsigned& count);
    vector<Message> queue;
    vector<Timer> timers;
    Message invoke;
    bool callbackPending = false, useResult = false;
    Word callbackAddress = 0;
    vector<FontObject> objects;
    static constexpr Word MemoryDC = 0x1000, FirstBitmap = 0x2000, DefaultBitmap = 0x1fff;
    DrawingContext screen, contexts[32];
    vector<Bitmap> bitmaps;
    DisplayState display;
    unsigned apiCost = 0;

    bool load(string_view file, const vector<string>& args);
    bool setup(const vector<string>& args);
    bool readImports(uint32_t rva, uint32_t length);
    bool fail(const string& reason);
    unsigned ptr() const { return info.x64 ? 8 : 4; }
    Word trim(Word a) const { return info.x64 ? a : uint32_t(a); }
    Byte* span(Word a, Word n, unsigned access = Read);
    Word read(Word a, unsigned n, unsigned access = Read);
    void write(Word a, unsigned bytes, Word value);
    Word pointer(Word a) { return read(a, ptr()); }
    void setPointer(Word a, Word value) { write(a, ptr(), value); }
    Word reserve(Word bytes);
    Word resizeBlock(Word a, Word bytes);
    bool release(Word a);
    Word lengthOf(Word a) const;
    Word allocateText(const string& s, bool wide);
    string text(Word a, bool wide, unsigned limit = MaxString, bool counted = false);
    unsigned putText(Word a, const string& s, bool wide, unsigned capacity, bool terminate = true);
    void print(const string& text);

    void push(Word value, unsigned n = 0);
    Word pop(unsigned n = 0);
    void instruction();
    Word arg(unsigned n);
    bool api();
    bool systemCall(const string& name, Word& value, unsigned& count);
    bool moduleCall(const string& name, Word& value, unsigned& count);
    Resource resource(Word type, Word name, bool wide, unsigned language = 0);
    bool resourceCall(const string& name, Word& value, unsigned& count);
    bool dialogCall(bool indirect, bool wide, Word& value);
    bool createDialog(Word address, unsigned bytes);
    bool appendControl(Control item, Word atom, const string& cls);
    Word comboMessage(Control& item, unsigned msg, Word w, Word l, bool wide);
    OpenFile* handle(Word id);
    int findFile(const string& key) const;
    int entry(const string& key) const;
    int newEntry(const string& key);
    bool isDirectory(const string& key) const;
    bool makeDirectory(const string& key, bool parents = false);
    bool removeDirectory(const string& key);
    bool pathCall(const string& name, Word& value, unsigned& count);
    bool shellCall(const string& name, Word& value, unsigned& count);
    Word openFile(const string& key, unsigned access, unsigned disposition);
    bool removeFile(const string& key);
    bool truncateFile(unsigned file, Word bytes);
    unsigned readFile(OpenFile& file, Word dest, Word size);
    bool writeFile(OpenFile& file, string_view data);
    bool fileCall(const string& name, Word& value, unsigned& count);
    bool streamCall(const string& name, Word& value);
    bool crtCall(const string& name, Word& value);
    bool sortCall();
    bool userCall(const string& name, Word& value, unsigned& count);
    bool menuCall(string_view fn, bool wide, Word& value, unsigned& count);
    bool rectCall(string_view fn, bool wide, Word& value, unsigned& count);
    bool fontCall(const string& name, Word& value, unsigned& count);
    bool windowCall(const string& name, Word& value, unsigned& count);
    bool drawCall(const string& name, Word& value, unsigned& count);
    DrawingContext* context(Word id);
    Bitmap* bitmap(Word handle);
    Word newBitmap(const BitmapFormat& format, const Byte* bits = nullptr, bool section = false);
    bool rasterCall(const string& name, Word& value, unsigned& count);
    bool displayCall(const string& name, Word& result, unsigned& count);
    bool displayMethod(unsigned method, Word& result, unsigned& count);
    bool render(DrawingContext& dc, Drawing d);
    uint32_t objectColor(Word handle) const;
    bool scan(const string& name, Word& value);
    string format(Word fmt, bool wide, unsigned from, Word list = 0);
    void callback(Word address, Message message, bool useResult = true);
    void enterCallback();
    void nextInChain();
    void leaveCallback();
    void post(Message message);
    void tickTimers();
    Control* control(Word handle);
    void changed() { ++window.revision; }
    void quit(uint32_t code);
    void pump(uint64_t now, unsigned n);
};

string hex(Word x);
string lower(string s);
string encodeWide(string_view text);
string decodeWide(string_view bytes);
}
