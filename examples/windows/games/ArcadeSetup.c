// A native 32-bit installer. All payloads are ordinary RT_RCDATA resources.
#include "arcade.h"

static int unpack(Word id, const Wide* path)
{
    Handle module = GetModuleHandleA(0);
    Handle resource = FindResourceW(module, (const Wide*)id, (const Wide*)10);
    if (!resource) return 0;
    Dword length = SizeofResource(module, resource);
    void* bytes = LockResource(LoadResource(module, resource));
    return length && bytes && storeData(path, bytes, length, 1);
}

static int install(int sky, int dock)
{
    if (!CreateDirectoryW(L"Mini Arcade", 0) || !CreateDirectoryW(L"Mini Arcade\\Art", 0)) return 0;
    if (sky && (!unpack(101, L"Mini Arcade\\DuskRun.exe") ||
                !unpack(102, L"Mini Arcade\\Art\\Dusk.bmp") ||
                !unpack(103, L"Mini Arcade\\Art\\Flight.bmp"))) return 0;
    if (dock && (!CreateDirectoryW(L"Mini Arcade\\Maps", 0) ||
                 !unpack(104, L"Mini Arcade\\TideYard.exe") ||
                 !unpack(105, L"Mini Arcade\\Art\\Port.bmp") ||
                 !unpack(106, L"Mini Arcade\\Art\\Tiles.bmp") ||
                 !unpack(107, L"Mini Arcade\\Maps\\Docks.dat"))) return 0;
    return 1;
}

static Result __stdcall setup(Handle w, unsigned message, Word key, Result value)
{
    if (message == WM_CREATE) {
        child(w, "STATIC", "Mini Arcade", 10, 0, 26, 15, 390, 36);
        child(w, "STATIC", "Choose which games to install.", 11, 0, 26, 55, 450, 24);
        child(w, "BUTTON", "Dusk Run", 101, 3, 26, 95, 200, 25);
        child(w, "STATIC", "Pilot a courier through the evening sky.", 12, 0, 53, 122, 420, 24);
        child(w, "BUTTON", "Tide Yard", 102, 3, 26, 163, 200, 25);
        child(w, "STATIC", "Push cargo onto the marked pads at the port.", 13, 0, 53, 190, 420, 24);
        child(w, "BUTTON", "Cancel", 2, 0, 214, 245, 116, 34);
        child(w, "BUTTON", "Install", 1, 1, 340, 245, 126, 34);
        CheckDlgButton(w, 101, 1);
        CheckDlgButton(w, 102, 1);
        return 0;
    }
    if (message == WM_COMMAND && key == 1) {
        int sky = IsDlgButtonChecked(w, 101), dock = IsDlgButtonChecked(w, 102);
        if (!sky && !dock) {
            MessageBoxW(w, L"Choose at least one game.", L"Mini Arcade", 0x40);
            return 0;
        }
        if (!install(sky, dock)) {
            MessageBoxW(w, L"Cannot create Mini Arcade. Use an empty destination.", L"Mini Arcade", 0x10);
            ExitProcess(1);
        }
        ExitProcess(0);
    }
    if ((message == WM_COMMAND && key == 2) || (message == WM_KEYDOWN && key == 27) || message == WM_CLOSE) ExitProcess(0);
    return DefWindowProcA(w, message, key, value);
}

void start(void)
{
    application(setup, "Arcade Setup", 492, 304);
}
