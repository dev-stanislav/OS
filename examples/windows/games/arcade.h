// The games have ordinary Windows imports and no MiniOS entry points.
#pragma once
#include "win.h"

WIN(kernel32, 8, int, CreateDirectoryW, (const Wide*, void*));
WIN(kernel32, 12, Handle, FindResourceW, (Handle, const Wide*, const Wide*));
WIN(kernel32, 8, Dword, SizeofResource, (Handle, Handle));
WIN(kernel32, 8, Handle, LoadResource, (Handle, Handle));
WIN(kernel32, 4, void*, LockResource, (Handle));
WIN(user32, 4, Handle, GetDC, (Handle));
WIN(user32, 8, int, ReleaseDC, (Handle, Handle));
WIN(user32, 24, Handle, LoadImageW, (Handle, const Wide*, unsigned, int, int, unsigned));
WIN(user32, 4, short, GetAsyncKeyState, (int));
WIN(user32, 4, Handle, SetCapture, (Handle));
WIN(user32, 0, int, ReleaseCapture, (void));
WIN(gdi32, 4, Handle, CreateCompatibleDC, (Handle));
WIN(gdi32, 12, Handle, CreateCompatibleBitmap, (Handle, int, int));
WIN(gdi32, 4, int, DeleteDC, (Handle));
WIN(gdi32, 36, int, BitBlt, (Handle, int, int, int, int, Handle, int, int, Dword));
WIN(msimg32, 44, int, TransparentBlt, (Handle, int, int, int, int, Handle, int, int, int, int, Dword));
WIN(winmm, 0, Dword, timeGetTime, (void));

#define WM_KEYDOWN 0x100
#define WM_ACTIVATEAPP 0x1c
#define WM_MOUSEMOVE 0x200
#define WM_LBUTTONDOWN 0x201
#define WM_LBUTTONUP 0x202
#define WM_RBUTTONDOWN 0x204
#define COPY 0x00cc0020
#define RGB(r, g, b) ((r) | ((g) << 8) | ((b) << 16))
#define INVALID ((Handle)(Result)-1)
#define WIDTH 640
#define HEIGHT 400

typedef struct {
    Handle dc, bitmap, previous;
} Layer;

static inline void drop(Layer* image)
{
    if (image->dc && image->previous) SelectObject(image->dc, image->previous);
    if (image->bitmap) DeleteObject(image->bitmap);
    if (image->dc) DeleteDC(image->dc);
    *image = (Layer){0};
}

static inline int layer(Layer* dest, Handle dc, const Wide* file)
{
    dest->dc = CreateCompatibleDC(dc);
    dest->bitmap = file ? LoadImageW(0, file, 0, 0, 0, 16) : CreateCompatibleBitmap(dc, WIDTH, HEIGHT);
    if (dest->bitmap && dest->dc) dest->previous = SelectObject(dest->dc, dest->bitmap);
    if (!dest->previous) { drop(dest); return 0; }
    SetBkMode(dest->dc, 1);
    return 1;
}

static inline void sprite(Handle to, int x, int y, int w, int h, Handle from, int u, int v)
{
    TransparentBlt(to, x, y, w, h, from, u, v, w, h, RGB(255, 0, 255));
}

static inline void label(Handle to, int x, int y, Dword color, const char* text)
{
    int n = 0;
    while (text[n]) ++n;
    SetTextColor(to, color);
    TextOutA(to, x, y, text, n);
}

static inline int loadData(const Wide* path, void* data, Dword size)
{
    Handle fp = CreateFileW(path, 0x80000000u, 1, 0, 3, 0, 0);
    if (fp == INVALID) return 0;
    Dword count = 0;
    int ok = GetFileSize(fp, 0) == size && ReadFile(fp, data, size, &count, 0) && count == size;
    CloseHandle(fp);
    return ok;
}

static inline int storeData(const Wide* path, const void* data, Dword bytes, int createNew)
{
    Handle fp = CreateFileW(path, 0x40000000u, 0, 0, createNew ? 1 : 2, 0, 0);
    if (fp == INVALID) return 0;
    Dword count = 0;
    int ok = WriteFile(fp, data, bytes, &count, 0) && count == bytes;
    return CloseHandle(fp) && ok;
}
