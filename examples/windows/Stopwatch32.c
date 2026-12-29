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
        static const int sine[] = {0, 105, 208, 309, 407, 500, 588, 669, 743, 809, 866, 914, 951, 978, 995, 1000};
        unsigned second = t / 1000 % 60, phase = second % 30;
        unsigned angle = phase <= 15 ? phase : 30 - phase;
        int x = sine[angle] * (second < 30 ? 26 : -26) / 1000;
        int y = sine[15 - angle] * (second < 15 || second > 45 ? -26 : 26) / 1000;
        Handle blue = CreateSolidBrush(0xe57721);
        Handle pen = CreatePen(0, 2, 0xe57721);
        Handle white = CreatePen(0, 3, 0xffffff);
        Handle previous = SelectObject(dc, blue);
        Handle oldPen = SelectObject(dc, pen);
        Ellipse(dc, 28, 28, 102, 102);
        Rectangle(dc, 28, 114, 30 + (t % 60000) * 314 / 60000, 120);
        SelectObject(dc, white);
        MoveToEx(dc, 65 + x, 65 + y, 0);
        LineTo(dc, 65, 65);
        LineTo(dc, 79, 72);
        Ellipse(dc, 61, 61, 69, 69);
        SelectObject(dc, oldPen);
        SelectObject(dc, previous);
        DeleteObject(white);
        DeleteObject(pen);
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
