// Ordinary Win32 program built with the platform ddraw.h and import libraries.
// Expected output is checked by the host from the rendered pixels, not by printing a pass message.
#define COBJMACROS
#define DIRECTDRAW_VERSION 0x0700
#include <windows.h>
#include <ddraw.h>

#define DD(call) do { if ((call) != DD_OK) return __LINE__; } while (0)
#define EXPECT(expr) do { if (!(expr)) return __LINE__; } while (0)

static int indexed(HWND window)
{
    LPDIRECTDRAW draw = NULL;
    LPDIRECTDRAW2 newer = NULL;
    LPDIRECTDRAWSURFACE screen = NULL, back = NULL, sprite = NULL;
    LPDIRECTDRAWPALETTE palette = NULL;
    DDSURFACEDESC desc;
    DDSCAPS caps;
    DDBLTFX fx;
    DDCOLORKEY key = {0, 0};
    PALETTEENTRY entries[256] = {{0}};
    entries[1].peBlue = 250;
    entries[2].peRed = 246;
    DD(DirectDrawCreate(NULL, &draw, NULL));
    DD(IDirectDraw_QueryInterface(draw, &IID_IDirectDraw2, (void**)&newer));
    IDirectDraw2_Release(newer);
    DD(IDirectDraw_SetCooperativeLevel(draw, window, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN));
    DD(IDirectDraw_SetDisplayMode(draw, 320, 200, 8));
    ZeroMemory(&desc, sizeof(desc));
    desc.dwSize = sizeof(desc);
    DD(IDirectDraw_GetDisplayMode(draw, &desc));
    EXPECT(desc.dwWidth == 320 && desc.dwHeight == 200 && desc.ddpfPixelFormat.dwRGBBitCount == 8);
    desc.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    desc.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    desc.dwBackBufferCount = 1;
    DD(IDirectDraw_CreateSurface(draw, &desc, &screen, NULL));
    DD(IDirectDraw_CreatePalette(draw, DDPCAPS_8BIT | DDPCAPS_ALLOW256, entries, &palette, NULL));
    DD(IDirectDrawSurface_SetPalette(screen, palette));
    caps.dwCaps = DDSCAPS_BACKBUFFER;
    DD(IDirectDrawSurface_GetAttachedSurface(screen, &caps, &back));
    ZeroMemory(&fx, sizeof(fx));
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = 1;
    DD(IDirectDrawSurface_Blt(back, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx));
    ZeroMemory(&desc, sizeof(desc));
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    desc.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    desc.dwWidth = 13;
    desc.dwHeight = 10;
    DD(IDirectDraw_CreateSurface(draw, &desc, &sprite, NULL));
    DD(IDirectDrawSurface_Lock(sprite, NULL, &desc, DDLOCK_WAIT, NULL));
    EXPECT(desc.lpSurface && desc.lPitch >= 13);
    ((BYTE*)desc.lpSurface)[3 * desc.lPitch + 2] = 2;
    EXPECT(IDirectDrawSurface_Lock(sprite, NULL, &desc, DDLOCK_WAIT, NULL) == DDERR_SURFACEBUSY);
    DD(IDirectDrawSurface_Unlock(sprite, desc.lpSurface));
    DD(IDirectDrawSurface_SetColorKey(sprite, DDCKEY_SRCBLT, &key));
    DD(IDirectDrawSurface_BltFast(back, 40, 30, sprite, NULL, DDBLTFAST_WAIT | DDBLTFAST_SRCCOLORKEY));
    DD(IDirectDrawSurface_Flip(screen, NULL, DDFLIP_WAIT));
    entries[2].peGreen = 96;
    DD(IDirectDrawPalette_SetEntries(palette, 0, 2, 1, &entries[2]));
    MessageBoxA(window, "Indexed frame", "Display", MB_OK);
    IDirectDrawSurface_Release(sprite);
    IDirectDrawPalette_Release(palette);
    IDirectDrawSurface_Release(back);
    IDirectDrawSurface_Release(screen);
    DD(IDirectDraw_RestoreDisplayMode(draw));
    IDirectDraw_Release(draw);
    return 0;
}

static int windowed(HWND window)
{
    LPDIRECTDRAW7 draw = NULL;
    LPDIRECTDRAWSURFACE7 surface = NULL, back = NULL;
    LPDIRECTDRAWCLIPPER clipper = NULL;
    DDSURFACEDESC2 desc;
    DDBLTFX fx;
    RECT box = {6, 7, 24, 25};
    HDC dc;
    DD(DirectDrawCreateEx(NULL, (void**)&draw, &IID_IDirectDraw7, NULL));
    DD(IDirectDraw7_SetCooperativeLevel(draw, window, DDSCL_NORMAL));
    ZeroMemory(&desc, sizeof(desc));
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS;
    desc.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    DD(IDirectDraw7_CreateSurface(draw, &desc, &surface, NULL));
    DD(IDirectDraw7_CreateClipper(draw, 0, &clipper, NULL));
    DD(IDirectDrawClipper_SetHWnd(clipper, 0, window));
    DD(IDirectDrawSurface7_SetClipper(surface, clipper));
    IDirectDrawClipper_Release(clipper);
    desc.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
    desc.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    desc.dwWidth = 160;
    desc.dwHeight = 120;
    desc.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    desc.ddpfPixelFormat.dwFlags = DDPF_RGB;
    desc.ddpfPixelFormat.dwRGBBitCount = 16;
    desc.ddpfPixelFormat.dwRBitMask = 0xf800;
    desc.ddpfPixelFormat.dwGBitMask = 0x07e0;
    desc.ddpfPixelFormat.dwBBitMask = 0x001f;
    DD(IDirectDraw7_CreateSurface(draw, &desc, &back, NULL));
    ZeroMemory(&fx, sizeof(fx));
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = 0x07e0;
    DD(IDirectDrawSurface7_Blt(back, NULL, NULL, NULL, DDBLT_COLORFILL, &fx));
    DD(IDirectDrawSurface7_Lock(back, &box, &desc, DDLOCK_WAIT, NULL));
    EXPECT(desc.lpSurface && desc.lPitch >= 320);
    *(WORD*)desc.lpSurface = 0xf800;
    DD(IDirectDrawSurface7_Unlock(back, &box));
    DD(IDirectDrawSurface7_GetDC(back, &dc));
    EXPECT(SetPixel(dc, 10, 20, RGB(0, 0, 255)) == RGB(0, 0, 255));
    DD(IDirectDrawSurface7_ReleaseDC(back, dc));
    box.left = 20;
    box.top = 10;
    box.right = 340;
    box.bottom = 250;
    DD(IDirectDrawSurface7_Blt(surface, &box, back, NULL, DDBLT_WAIT, NULL));
    DD(IDirectDrawSurface7_Lock(surface, NULL, &desc, DDLOCK_READONLY | DDLOCK_WAIT, NULL));
    EXPECT(desc.ddpfPixelFormat.dwRGBBitCount == 32 && desc.lPitch >= 320 * 4);
    EXPECT((*(DWORD*)((BYTE*)desc.lpSurface + desc.lPitch * 24 + 32 * 4) & 0xffffff) == 0xff0000);
    DD(IDirectDrawSurface7_Unlock(surface, NULL));
    IDirectDrawSurface7_Release(back);
    IDirectDrawSurface7_Release(surface);
    IDirectDraw7_Release(draw);
    return 0;
}

static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM key, LPARAM value)
{
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(window, message, key, value);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR args, int show)
{
    WNDCLASSA cls = {0};
    (void)previous;
    (void)show;
    cls.hInstance = instance;
    cls.lpfnWndProc = proc;
    cls.lpszClassName = "Display";
    EXPECT(RegisterClassA(&cls) != 0);
    HWND window = CreateWindowA("Display", "Display", WS_POPUP | WS_VISIBLE, 0, 0, 320, 240, NULL, NULL, instance, NULL);
    EXPECT(window != NULL);
    if (args[0] == '8') return indexed(window);
    return windowed(window);
}
