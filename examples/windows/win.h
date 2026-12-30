// Small, SDK-free subset of the Windows declarations used by these examples.
// The source builds as a regular PE application with clang and lld-link.
#pragma once
typedef __UINTPTR_TYPE__ Word;
typedef __INTPTR_TYPE__ Result;
typedef unsigned Dword;
typedef __WCHAR_TYPE__ Wide;
typedef void* Handle;
typedef Result (__stdcall *Procedure)(Handle, unsigned, Word, Result);

typedef struct {
    int left, top, right, bottom;
} Rect;
typedef struct {
    unsigned style;
    Procedure procedure;
    int classExtra, windowExtra;
    Handle instance, icon, cursor, background;
    const char *menu, *name;
} Class;
typedef struct {
    Handle target;
    unsigned message;
    Word wParam;
    Result lParam;
    Dword time;
    int x, y;
    Dword reserved;
} Message;
typedef struct {
    Handle dc;
    int erase;
    Rect rect;
    int restore, update;
    unsigned char reserved[32];
} Paint;

#define WIN(library, bytes, result, name, params) __declspec(dllimport) result __stdcall name params
#define CRT(result, name, params) __declspec(dllimport) result __cdecl name params
WIN(kernel32, 4, void, ExitProcess, (unsigned));
WIN(kernel32, 4, Handle, GetStdHandle, (Dword));
WIN(kernel32, 20, int, WriteFile, (Handle, const void*, Dword, Dword*, void*));
WIN(kernel32, 20, int, ReadFile, (Handle, void*, Dword, Dword*, void*));
WIN(kernel32, 4, Handle, GetModuleHandleA, (const char*));
WIN(kernel32, 28, Handle, CreateFileW, (const Wide*, Dword, Dword, void*, Dword, Dword, Handle));
WIN(kernel32, 4, int, CloseHandle, (Handle));
WIN(kernel32, 8, Dword, GetFileSize, (Handle, Dword*));
WIN(kernel32, 0, Dword, GetLastError, (void));
WIN(kernel32, 0, Dword, GetTickCount, (void));
WIN(user32, 16, int, MessageBoxW, (Handle, const Wide*, const Wide*, unsigned));
WIN(user32, 4, unsigned short, RegisterClassA, (const Class*));
WIN(user32, 8, Handle, LoadCursorA, (Handle, const char*));
WIN(user32, 48, Handle, CreateWindowExA,
    (Dword, const char*, const char*, Dword, int, int, int, int, Handle, Handle, Handle, void*));
WIN(user32, 48, Handle, CreateWindowExW,
    (Dword, const Wide*, const Wide*, Dword, int, int, int, int, Handle, Handle, Handle, void*));
WIN(user32, 12, int, SetDlgItemTextW, (Handle, int, const Wide*));
WIN(user32, 16, unsigned, GetDlgItemTextW, (Handle, int, Wide*, int));
WIN(user32, 12, int, CheckDlgButton, (Handle, int, unsigned));
WIN(user32, 8, unsigned, IsDlgButtonChecked, (Handle, int));
WIN(user32, 8, int, ShowWindow, (Handle, int));
WIN(user32, 4, int, UpdateWindow, (Handle));
WIN(user32, 16, int, GetMessageW, (Message*, Handle, unsigned, unsigned));
WIN(user32, 4, int, TranslateMessage, (const Message*));
WIN(user32, 4, Result, DispatchMessageW, (const Message*));
WIN(user32, 16, Result, DefWindowProcA, (Handle, unsigned, Word, Result));
WIN(user32, 4, void, PostQuitMessage, (int));
WIN(user32, 12, int, SetDlgItemTextA, (Handle, int, const char*));
WIN(user32, 16, unsigned, GetDlgItemTextA, (Handle, int, char*, int));
WIN(user32, 8, Handle, BeginPaint, (Handle, Paint*));
WIN(user32, 8, int, EndPaint, (Handle, const Paint*));
WIN(user32, 16, Word, SetTimer, (Handle, Word, unsigned, void*));
WIN(user32, 8, int, KillTimer, (Handle, Word));
WIN(user32, 12, int, InvalidateRect, (Handle, const Rect*, int));
WIN(gdi32, 20, int, TextOutA, (Handle, int, int, const char*, int));
WIN(gdi32, 8, Dword, SetTextColor, (Handle, Dword));
WIN(gdi32, 8, int, SetBkMode, (Handle, int));
WIN(gdi32, 4, Handle, CreateSolidBrush, (Dword));
WIN(gdi32, 12, Handle, CreatePen, (int, int, Dword));
WIN(gdi32, 16, int, MoveToEx, (Handle, int, int, void*));
WIN(gdi32, 12, int, LineTo, (Handle, int, int));
WIN(gdi32, 8, Handle, SelectObject, (Handle, Handle));
WIN(gdi32, 4, int, DeleteObject, (Handle));
WIN(gdi32, 20, int, Ellipse, (Handle, int, int, int, int));
WIN(gdi32, 20, int, Rectangle, (Handle, int, int, int, int));
CRT(int, printf, (const char*, ...));
CRT(int, sprintf, (char*, const char*, ...));
CRT(int, atoi, (const char*));

#define WM_CREATE 1
#define WM_DESTROY 2
#define WM_PAINT 15
#define WM_CLOSE 16
#define WM_COMMAND 273
#define WM_TIMER 275

static inline Handle child(Handle parent, const char* type, const char* text, Word id, unsigned style,
                           int x, int y, int width, int height)
{
    return CreateWindowExA(0, type, text, 0x50000000 | style, x, y, width, height, parent, (Handle)id, GetModuleHandleA(0), 0);
}

static inline Handle edit(Handle parent, Word id, unsigned style, int x, int y, int width, int height)
{
    return CreateWindowExW(0, L"EDIT", L"", 0x50800000 | style, x, y, width, height, parent, (Handle)id, GetModuleHandleA(0), 0);
}

static inline void application(Procedure proc, const char* title, int width, int height)
{
    Class cls = {0};
    cls.procedure = proc;
    cls.instance = GetModuleHandleA(0);
    cls.name = "MiniExample";
    cls.cursor = LoadCursorA(0, (const char*)32512);
    cls.background = (Handle)6;
    if (!RegisterClassA(&cls)) ExitProcess(1);
    Handle w = CreateWindowExA(0, cls.name, title, 0x00ca0000, 120, 120, width + 16, height + 39, 0, 0, cls.instance, 0);
    if (!w) ExitProcess(2);
    ShowWindow(w, 1);
    UpdateWindow(w);
    Message message;
    int status;
    // Keep WM_CHAR in UTF-16 for wide EDIT controls, even in a window
    // registered with RegisterClassA. ANSI retrieval loses Ukrainian text.
    while ((status = GetMessageW(&message, 0, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    ExitProcess(status < 0 ? 3 : (unsigned)message.wParam);
}
