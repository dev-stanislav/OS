#include "win.h"

static int count;

static Result __stdcall window(Handle w, unsigned message, Word param, Result data)
{
    if (message == WM_CREATE) {
        child(w, "STATIC", "Counter", 10, 1, 20, 20, 336, 28);
        child(w, "STATIC", "0", 11, 1, 20, 55, 336, 36);
        child(w, "BUTTON", "-1", 1, 0, 28, 112, 96, 36);
        child(w, "BUTTON", "Reset", 2, 0, 140, 112, 96, 36);
        child(w, "BUTTON", "+1", 3, 0, 252, 112, 96, 36);
        return 0;
    }
    if (message == WM_COMMAND) {
        if (param == 1 && count > -999999) --count;
        if (param == 2) count = 0;
        if (param == 3 && count < 999999) ++count;
        char value[24];
        sprintf(value, "%d", count);
        SetDlgItemTextA(w, 11, value);
        return 0;
    }
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(w, message, param, data);
}

void start(void) { application(window, "Counter  |  Windows x64", 376, 176); }
