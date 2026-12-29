// An ordinary Win32 program built with the MinGW headers, CRT and resource compiler.
#include <windows.h>

static void calculate(HWND window)
{
    BOOL ok;
    WCHAR text[96];
    UINT items = GetDlgItemInt(window, 10, &ok, FALSE);
    LRESULT index = SendDlgItemMessageW(window, 11, CB_GETCURSEL, 0, 0);
    LRESULT size = SendDlgItemMessageW(window, 11, CB_GETITEMDATA, index, 0);
    if (!ok || !items || items > 99999 || size < 1 || size > 12) {
        LoadStringW(NULL, 102, text, 96);
    } else {
        UINT boxes = (items + (UINT)size - 1) / (UINT)size;
        wsprintfW(text, L"%u boxes, %u free slots", boxes, boxes * (UINT)size - items);
    }
    SetDlgItemTextW(window, 12, text);
}

static INT_PTR CALLBACK planner(HWND window, UINT message, WPARAM id, LPARAM param)
{
    if (message == WM_INITDIALOG) {
        WCHAR title[40], label[28];
        const WORD *sizes = (const WORD *)param;
        if (!LoadStringW(NULL, 101, title, 40)) return EndDialog(window, -1);
        SetWindowTextW(window, title);
        for (int i = 0; i < 3; ++i) {
            wsprintfW(label, L"%d items", sizes[i]);
            LRESULT at = SendDlgItemMessageW(window, 11, CB_ADDSTRING, 0, (LPARAM)label);
            SendDlgItemMessageW(window, 11, CB_SETITEMDATA, at, sizes[i]);
        }
        SendDlgItemMessageW(window, 11, CB_SETCURSEL, 1, 0);
        SetDlgItemInt(window, 10, 18, FALSE);
        calculate(window);
        return TRUE;
    }
    if (message == WM_COMMAND) {
        if (LOWORD(id) == IDCANCEL || LOWORD(id) == 9) return EndDialog(window, LOWORD(id));
        if (LOWORD(id) == IDOK || (LOWORD(id) == 11 && HIWORD(id) == CBN_SELCHANGE)) {
            calculate(window);
            return TRUE;
        }
    }
    return FALSE;
}

static INT_PTR CALLBACK details(HWND window, UINT message, WPARAM id, LPARAM param)
{
    if (message == WM_COMMAND && (LOWORD(id) == IDOK || LOWORD(id) == IDCANCEL))
        return EndDialog(window, IDOK);
    return message == WM_INITDIALOG;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR line, int show)
{
    HRSRC data = FindResourceW(instance, MAKEINTRESOURCEW(201), MAKEINTRESOURCEW(10));
    if (!data || SizeofResource(instance, data) != 6) return 1;
    const WORD *sizes = (const WORD *)LockResource(LoadResource(instance, data));
    if (!sizes) return 2;
    INT_PTR outcome = DialogBoxParamW(instance, MAKEINTRESOURCEW(301), NULL, planner, (LPARAM)sizes);
    if (outcome == 9)
        return DialogBoxW(instance, L"DETAILS", NULL, details) == IDOK ? 0 : 3;
    return outcome == IDCANCEL ? 0 : 4;
}
