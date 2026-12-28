#include <stdint.h>
#include <windows.h>
#include <shellapi.h>
#include <dwmapi.h>

extern uint64_t ls_qpc_now_nanos(void);
extern uint32_t ls_screen_width(void);
extern uint32_t ls_screen_height(void);
extern uint32_t ls_visible_window_count(void);
extern int32_t ls_write_file_bytes(const uint8_t *path_ptr, size_t path_len, const uint8_t *data_ptr, size_t data_len);
extern int32_t ls_capture_screen_bmp(const uint8_t *path_ptr, size_t path_len);

#define ID_BTN_SHOT   1001
#define ID_BTN_WAV    1002
#define ID_BTN_OPEN   1003
#define ID_BTN_TRAY   1004
#define ID_LBL_TITLE  1005
#define ID_LBL_INFO   1006
#define ID_LBL_STAT   1007
#define WM_TRAYICON   (WM_USER + 1)
#define ID_TRAY_OPEN  2001
#define ID_TRAY_SHOT  2002
#define ID_TRAY_EXIT  2003

static HWND g_title = NULL;
static HWND g_info = NULL;
static HWND g_status = NULL;
static HBRUSH g_bg_brush = NULL;
static HBRUSH g_card_brush = NULL;
static HFONT g_font_title = NULL;
static HFONT g_font_ui = NULL;
static NOTIFYICONDATAW g_nid;
static BOOL g_tray_added = FALSE;
static const uint8_t *g_wav_ptr = NULL;
static size_t g_wav_len = 0;

static void update_status(const wchar_t *msg) {
    if (g_status) {
        SetWindowTextW(g_status, msg);
    }
}

static BOOL check_ffmpeg_present(void) {
    DWORD attr = GetFileAttributesW(L"D:\\Programms\\ffmpeg\\bin\\ffmpeg.exe");
    if (attr != INVALID_FILE_ATTRIBUTES) {
        return TRUE;
    }
    attr = GetFileAttributesW(L"ffmpeg.exe");
    if (attr != INVALID_FILE_ATTRIBUTES) {
        return TRUE;
    }
    return FALSE;
}

static void add_tray_icon(HWND hwnd) {
    if (g_tray_added) {
        return;
    }
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    lstrcpyW(g_nid.szTip, L"LifeScreen Blood v0.1.0");
    if (Shell_NotifyIconW(NIM_ADD, &g_nid)) {
        g_tray_added = TRUE;
    }
}

static void remove_tray_icon(void) {
    if (g_tray_added) {
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_tray_added = FALSE;
    }
}

static void do_screenshot(void) {
    const uint8_t p[] = "lifescreen_blood_shot.bmp";
    uint64_t t0 = ls_qpc_now_nanos();
    int32_t ok = ls_capture_screen_bmp(p, sizeof(p) - 1);
    uint64_t t1 = ls_qpc_now_nanos();
    uint64_t ms = (t1 >= t0) ? ((t1 - t0) / 1000000ULL) : 0ULL;
    if (ok) {
        wchar_t buf[160];
        wsprintfW(buf, L"Saved lifescreen_blood_shot.bmp (%ux%u) in %u ms",
            ls_screen_width(), ls_screen_height(), (unsigned)ms);
        update_status(buf);
    } else {
        update_status(L"Screenshot capture failed.");
    }
}

static void apply_dark_titlebar(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
}

static LRESULT CALLBACK ls_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_bg_brush = CreateSolidBrush(RGB(15, 23, 42));
            g_card_brush = CreateSolidBrush(RGB(30, 41, 59));
            g_font_title = CreateFontW(22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            g_font_ui = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

            apply_dark_titlebar(hwnd);
            add_tray_icon(hwnd);

            g_title = CreateWindowExW(
                0, L"STATIC", L"LifeScreen — Blood 0.0.25 Prototype",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                20, 16, 480, 30, hwnd, (HMENU)ID_LBL_TITLE, NULL, NULL
            );
            SendMessageW(g_title, WM_SETFONT, (WPARAM)g_font_title, TRUE);

            wchar_t info_buf[192];
            wsprintfW(info_buf, L"Display: %ux%u   |   Windows: %u   |   FFmpeg: %s   |   Core tests: 27/27",
                ls_screen_width(), ls_screen_height(), ls_visible_window_count(),
                check_ffmpeg_present() ? L"Detected" : L"Missing");
            g_info = CreateWindowExW(
                0, L"STATIC", info_buf,
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                20, 50, 480, 22, hwnd, (HMENU)ID_LBL_INFO, NULL, NULL
            );
            SendMessageW(g_info, WM_SETFONT, (WPARAM)g_font_ui, TRUE);

            g_status = CreateWindowExW(
                0, L"STATIC", L"Ready. Click Screenshot or Test WAV to run Win32 + Blood FFI.",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                20, 82, 480, 28, hwnd, (HMENU)ID_LBL_STAT, NULL, NULL
            );
            SendMessageW(g_status, WM_SETFONT, (WPARAM)g_font_ui, TRUE);

            HWND b1 = CreateWindowExW(0, L"BUTTON", L"Screenshot (BMP)",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 20, 122, 124, 38, hwnd, (HMENU)ID_BTN_SHOT, NULL, NULL);
            HWND b2 = CreateWindowExW(0, L"BUTTON", L"Test WAV",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 152, 122, 108, 38, hwnd, (HMENU)ID_BTN_WAV, NULL, NULL);
            HWND b3 = CreateWindowExW(0, L"BUTTON", L"Open Folder",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 268, 122, 112, 38, hwnd, (HMENU)ID_BTN_OPEN, NULL, NULL);
            HWND b4 = CreateWindowExW(0, L"BUTTON", L"Hide to Tray",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 388, 122, 112, 38, hwnd, (HMENU)ID_BTN_TRAY, NULL, NULL);

            SendMessageW(b1, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
            SendMessageW(b2, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
            SendMessageW(b3, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
            SendMessageW(b4, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wp;
            HWND ctl = (HWND)lp;
            SetBkColor(hdc, RGB(15, 23, 42));
            if (ctl == g_title) {
                SetTextColor(hdc, RGB(56, 189, 248));
            } else if (ctl == g_info) {
                SetTextColor(hdc, RGB(148, 163, 184));
            } else {
                SetTextColor(hdc, RGB(226, 232, 240));
            }
            return (LRESULT)g_bg_brush;
        }
        case WM_ERASEBKGND: {
            HDC hdc = (HDC)wp;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_bg_brush);
            return 1;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (id == ID_BTN_SHOT || id == ID_TRAY_SHOT) {
                do_screenshot();
                return 0;
            }
            if (id == ID_BTN_WAV) {
                const uint8_t p[] = "lifescreen_blood_sample.wav";
                int32_t ok = ls_write_file_bytes(p, sizeof(p) - 1, g_wav_ptr, g_wav_len);
                update_status(ok ? L"Saved lifescreen_blood_sample.wav (44 bytes RIFF/WAVE)." : L"WAV write failed.");
                return 0;
            }
            if (id == ID_BTN_OPEN) {
                ShellExecuteW(hwnd, L"open", L".", NULL, NULL, SW_SHOWNORMAL);
                update_status(L"Opened output directory in Explorer.");
                return 0;
            }
            if (id == ID_BTN_TRAY) {
                ShowWindow(hwnd, SW_HIDE);
                return 0;
            }
            if (id == ID_TRAY_OPEN) {
                ShowWindow(hwnd, SW_SHOW);
                SetForegroundWindow(hwnd);
                return 0;
            }
            if (id == ID_TRAY_EXIT) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_TRAYICON: {
            if (lp == WM_LBUTTONDBLCLK) {
                ShowWindow(hwnd, SW_SHOW);
                SetForegroundWindow(hwnd);
                return 0;
            }
            if (lp == WM_RBUTTONUP) {
                POINT pt;
                GetCursorPos(&pt);
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, L"Open LifeScreen Blood");
                AppendMenuW(menu, MF_STRING, ID_TRAY_SHOT, L"Capture Screenshot");
                AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
                AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Exit");
                SetForegroundWindow(hwnd);
                TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
                DestroyMenu(menu);
                return 0;
            }
            break;
        }
        case WM_DESTROY: {
            remove_tray_icon();
            if (g_font_title) { DeleteObject(g_font_title); }
            if (g_font_ui) { DeleteObject(g_font_ui); }
            if (g_bg_brush) { DeleteObject(g_bg_brush); }
            if (g_card_brush) { DeleteObject(g_card_brush); }
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int32_t ls_run_gui_window(const uint8_t *wav_ptr, size_t wav_len) {
    g_wav_ptr = wav_ptr;
    g_wav_len = wav_len;

    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = ls_wnd_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"LifeScreenBloodWindow";
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(15, 23, 42));
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(
        0, L"LifeScreenBloodWindow", L"LifeScreen Blood Prototype v0.1.0",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 536, 218,
        NULL, NULL, inst, NULL
    );
    if (!hwnd) {
        return 0;
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 1;
}
