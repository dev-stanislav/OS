#include "win.h"

// A regular Win32 editor. The same Win32 file operations use a private
// per-application drive in MiniOS and the working directory on Windows.
static Wide buffer[16384];
static int dirty;

static void load(Handle w)
{
    Handle file = CreateFileW(L"notes.txt", 0x80000000, 1, 0, 3, 0x80, 0);
    if (file == (Handle)-1) {
        if (GetLastError() != 2) SetDlgItemTextA(w, 10, "Could not read notes.txt");
        return;
    }
    Dword bytes = GetFileSize(file, 0), got = 0;
    if (bytes < sizeof(buffer) && !(bytes & 1) && ReadFile(file, buffer, bytes, &got, 0) && got == bytes) {
        buffer[bytes / 2] = 0;
        SetDlgItemTextW(w, 11, buffer[0] == 0xfeff ? buffer + 1 : buffer);
        SetDlgItemTextA(w, 10, "notes.txt");
        dirty = 0;
    } else SetDlgItemTextA(w, 10, "Unable to open notes.txt");
    CloseHandle(file);
}

static int save(Handle w)
{
    buffer[0] = 0xfeff;
    unsigned units = GetDlgItemTextW(w, 11, buffer + 1, 16383);
    if (units >= 16382) {
        SetDlgItemTextA(w, 10, "Note is too long to save");
        return 0;
    }
    Handle file = CreateFileW(L"notes.txt", 0x40000000, 0, 0, 2, 0x80, 0);
    Dword n = 0, bytes = 2 * (units + 1);
    int ok = file != (Handle)-1 && WriteFile(file, buffer, bytes, &n, 0) && bytes == n;
    if (file != (Handle)-1) CloseHandle(file);
    if (ok) dirty = 0;
    SetDlgItemTextA(w, 10, ok ? "Saved to notes.txt" : "Could not save the note");
    return ok;
}

static Result __stdcall window(Handle w, unsigned message, Word param, Result data)
{
    if (message == WM_CREATE) {
        child(w, "STATIC", "New note", 10, 0, 20, 16, 296, 30);
        child(w, "BUTTON", "Save", 1, 1, 397, 12, 104, 34);
        edit(w, 11, 0x00201044, 18, 58, 484, 250);
        load(w);
        return 0;
    }
    if (message == WM_COMMAND) {
        if (param == 1) save(w);
        if (param == 0x0300000b) {
            dirty = 1;
            SetDlgItemTextA(w, 10, "Unsaved changes");
        }
        return 0;
    }
    if (message == WM_CLOSE && dirty) {
        int answer = MessageBoxW(w, L"Save your changes before closing?", L"Notes", 0x23);
        if (answer == 2 || (answer == 6 && !save(w))) return 0;
    }
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(w, message, param, data);
}

void start(void) { application(window, "Notes  |  Windows x64", 520, 326); }
