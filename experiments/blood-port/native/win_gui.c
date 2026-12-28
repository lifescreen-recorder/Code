#include <stdint.h>
#include <windows.h>
#include <shellapi.h>

extern uint64_t ls_qpc_now_nanos(void);
extern uint32_t ls_screen_width(void);
extern uint32_t ls_screen_height(void);
extern uint32_t ls_visible_window_count(void);
extern int32_t ls_write_file_bytes(const uint8_t *path_ptr, size_t path_len, const uint8_t *data_ptr, size_t data_len);
extern int32_t ls_capture_screen_bmp(const uint8_t *path_ptr, size_t path_len);

#define ID_BTN_SHOT 1001
#define ID_BTN_WAV  1002
#define ID_BTN_TRAY 1003
#define ID_LBL_STAT 1004
#define WM_TRAYICON (WM_USER + 1)
#define ID_TRAY_OPEN 2001
#define ID_TRAY_EXIT 2002

static HWND g_status = NULL;
static NOTIFYICONDATAW g_nid;
static BOOL g_tray_added = FALSE;
static const uint8_t *g_wav_ptr = NULL;
static size_t g_wav_len = 0;

static void update_status(const wchar_t *msg) {
    if (g_status) {
        SetWindowTextW(g_status, msg);
    }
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
    lstrcpyW(g_nid.szTip, L"LifeScreen Blood Prototype");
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

static LRESULT CALLBACK ls_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            add_tray_icon(hwnd);
            g_status = CreateWindowExW(
                0, L"STATIC", L"Ready — Blood 0.0.25 + Win32 FFI",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                16, 16, 440, 44, hwnd, (HMENU)ID_LBL_STAT, NULL, NULL
            );
            CreateWindowExW(
                0, L"BUTTON", L"Screenshot (BMP)",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                16, 72, 140, 36, hwnd, (HMENU)ID_BTN_SHOT, NULL, NULL
            );
            CreateWindowExW(
                0, L"BUTTON", L"Test WAV (48kHz)",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                168, 72, 140, 36, hwnd, (HMENU)ID_BTN_WAV, NULL, NULL
            );
            CreateWindowExW(
                0, L"BUTTON", L"Hide to Tray",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                320, 72, 136, 36, hwnd, (HMENU)ID_BTN_TRAY, NULL, NULL
            );
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (id == ID_BTN_SHOT) {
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
                    update_status(L"Screenshot failed");
                }
                return 0;
            }
            if (id == ID_BTN_WAV) {
                const uint8_t p[] = "lifescreen_blood_sample.wav";
                int32_t ok = ls_write_file_bytes(p, sizeof(p) - 1, g_wav_ptr, g_wav_len);
                update_status(ok ? L"Saved lifescreen_blood_sample.wav (44 bytes RIFF/WAVE)" : L"WAV write failed");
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
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(
        0, L"LifeScreenBloodWindow", L"LifeScreen Blood Prototype v0.1.0",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 488, 168,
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
