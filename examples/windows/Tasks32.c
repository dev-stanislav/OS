#include "win.h"

CRT(void*, fopen, (const char*, const char*));
CRT(int, fclose, (void*));
CRT(unsigned, fread, (void*, unsigned, unsigned, void*));
CRT(unsigned, fwrite, (const void*, unsigned, unsigned, void*));

enum { Count = 4, Size = 160 };
static struct {
    Wide text[Count][Size];
    unsigned checked[Count];
} list;

static void summary(Handle w)
{
    unsigned done = 0;
    for (int i = 0; i < Count; ++i) done += IsDlgButtonChecked(w, 20 + i) == 1;
    char description[64];
    sprintf(description, "%u of %d complete", done, Count);
    SetDlgItemTextA(w, 10, description);
}

static int save(Handle w)
{
    for (int i = 0; i < Count; ++i) {
        unsigned n = GetDlgItemTextW(w, 30 + i, list.text[i], Size);
        if (n >= Size - 1) return 0;
        list.checked[i] = IsDlgButtonChecked(w, 20 + i);
    }
    void* stream = fopen("tasks.dat", "wb");
    if (!stream) return 0;
    int ok = fwrite(&list, sizeof(list), 1, stream) == 1;
    return fclose(stream) == 0 && ok;
}

static Result __stdcall window(Handle w, unsigned message, Word param, Result data)
{
    if (message == WM_CREATE) {
        void* stream = fopen("tasks.dat", "rb");
        int found = stream && fread(&list, sizeof(list), 1, stream) == 1;
        if (stream) fclose(stream);
        child(w, "STATIC", "", 10, 0, 22, 16, 200, 30);
        child(w, "BUTTON", "Uncheck all", 1, 0, 279, 14, 122, 32);
        for (int i = 0; i < Count; ++i) {
            int y = 60 + 48 * i;
            child(w, "BUTTON", "", 20 + i, 3, 23, y, 28, 32);
            edit(w, 30 + i, 128, 58, y, 343, 32);
            if (found) {
                list.text[i][Size - 1] = 0;
                SetDlgItemTextW(w, 30 + i, list.text[i]);
                CheckDlgButton(w, 20 + i, list.checked[i] == 1);
            }
        }
        summary(w);
        return 0;
    }
    if (message == WM_COMMAND) {
        if (param == 1)
            for (int i = 0; i < Count; ++i) CheckDlgButton(w, 20 + i, 0);
        summary(w);
        return 0;
    }
    if (message == WM_CLOSE && !save(w)) {
        int response = MessageBoxW(w, L"Could not save. Use fewer than 159 characters per task.\nClose anyway?", L"Tasks", 0x34);
        if (response != 6) return 0;
    }
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(w, message, param, data);
}

void start(void) { application(window, "Tasks  |  Windows x86", 422, 254); }
