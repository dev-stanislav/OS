#include "win.h"

static Dword begin, elapsed;
static int running;

static Result __stdcall window(Handle w, unsigned message, Word param, Result data)
{
    if (message == WM_CREATE) {
        child(w, "BUTTON", "Start", 1, 0, 28, 142, 148, 36);
        child(w, "BUTTON", "Reset", 2, 0, 196, 142, 148, 36);
        return 0;
    }
    if (message == WM_COMMAND) {
        if (param == 1) {
            if (running) {
                elapsed += GetTickCount() - begin;
                KillTimer(w, 1);
            } else {
                begin = GetTickCount();
                SetTimer(w, 1, 100, 0);
            }
            running = !running;
            SetDlgItemTextA(w, 1, running ? "Pause" : "Start");
        } else if (param == 2) {
            elapsed = 0;
            begin = GetTickCount();
        }
        InvalidateRect(w, 0, 1);
        return 0;
    }
    if (message == WM_TIMER) { InvalidateRect(w, 0, 1); return 0; }
    if (message == WM_PAINT) {
        Dword t = elapsed + (running ? GetTickCount() - begin : 0);
        Paint paint;
        Handle dc = BeginPaint(w, &paint);
        Handle blue = CreateSolidBrush(0xe57721);
        Handle previous = SelectObject(dc, blue);
        Ellipse(dc, 28, 28, 102, 102);
        Rectangle(dc, 28, 114, 30 + (t % 60000) * 314 / 60000, 120);
        SelectObject(dc, previous);
        DeleteObject(blue);
        SetBkMode(dc, 1);
        SetTextColor(dc, 0x5b361b);
        TextOutA(dc, 122, 36, "Elapsed time", 12);
        char label[40];
        int length = sprintf(label, "%02u:%02u.%u", t / 60000, t / 1000 % 60, t / 100 % 10);
        TextOutA(dc, 122, 68, label, length);
        EndPaint(w, &paint);
        return 0;
    }
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(w, message, param, data);
}

void start(void) { application(window, "Stopwatch  |  Windows x86", 372, 200); }
