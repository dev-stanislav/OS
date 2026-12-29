#include "win.h"

static Result __stdcall window(Handle w, unsigned message, Word param, Result data)
{
    if (message == WM_CREATE) {
        child(w, "STATIC", "Temperature in whole degrees", 10, 0, 24, 20, 332, 26);
        child(w, "EDIT", "20", 11, 0x00800080, 24, 54, 332, 32);
        child(w, "BUTTON", "C to F", 1, 0, 24, 106, 156, 34);
        child(w, "BUTTON", "F to C", 2, 0, 200, 106, 156, 34);
        child(w, "STATIC", "Choose a conversion", 12, 1, 24, 164, 332, 28);
        return 0;
    }
    if (message == WM_COMMAND && (param == 1 || param == 2)) {
        char input[16], result[64];
        int length = GetDlgItemTextA(w, 11, input, sizeof(input));
        int start = *input == '-';
        if (length <= start || length - start > 6) {
            SetDlgItemTextA(w, 12, "Enter up to six digits");
            return 0;
        }
        for (int i = start; i < length; ++i) {
            if (input[i] < '0' || input[i] > '9') {
                SetDlgItemTextA(w, 12, "Enter a whole number");
                return 0;
            }
        }
        int n = atoi(input);
        int tenths = param == 1 ? n * 18 + 320 : (n - 32) * 50 / 9;
        int abs = tenths < 0 ? -tenths : tenths;
        sprintf(result, "%s%d.%d %s", tenths < 0 ? "-" : "", abs / 10, abs % 10, param == 1 ? "F" : "C");
        SetDlgItemTextA(w, 12, result);
        return 0;
    }
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(w, message, param, data);
}

void start(void) { application(window, "Temperature  |  Windows x64", 380, 210); }
