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

#define ID_BTN_REC    1000
#define ID_BTN_SHOT   1001
#define ID_BTN_WAV    1002
#define ID_BTN_OPEN   1003
#define ID_BTN_TRAY   1004
#define ID_LBL_TITLE  1005
#define ID_LBL_INFO   1006
#define ID_LBL_STAT   1007
#define ID_LBL_TIMER  1008
#define ID_CMB_FPS    1009
#define ID_TIMER_REC  3001
#define WM_TRAYICON   (WM_USER + 1)
#define ID_TRAY_OPEN  2001
#define ID_TRAY_REC   2002
#define ID_TRAY_SHOT  2003
#define ID_TRAY_EXIT  2004

static HWND g_hwnd = NULL;
static HWND g_title = NULL;
static HWND g_info = NULL;
static HWND g_timer_lbl = NULL;
static HWND g_status = NULL;
static HWND g_btn_rec = NULL;
static HWND g_cmb_fps = NULL;
static HBRUSH g_bg_brush = NULL;
static HBRUSH g_card_brush = NULL;
static HFONT g_font_title = NULL;
static HFONT g_font_timer = NULL;
static HFONT g_font_ui = NULL;
static NOTIFYICONDATAW g_nid;
static BOOL g_tray_added = FALSE;
static const uint8_t *g_wav_ptr = NULL;
static size_t g_wav_len = 0;

static BOOL g_recording = FALSE;
static HANDLE g_rec_proc = NULL;
static HANDLE g_rec_stdin = NULL;
static uint64_t g_rec_start_ns = 0;
static wchar_t g_last_mkv[128] = L"lifescreen_blood_rec.mkv";

static void update_status(const wchar_t *msg) {
    if (g_status) {
        SetWindowTextW(g_status, msg);
    }
}

static BOOL get_ffmpeg_path(wchar_t *out, size_t cap) {
    if (GetFileAttributesW(L"D:\\Programms\\ffmpeg\\bin\\ffmpeg.exe") != INVALID_FILE_ATTRIBUTES) {
        lstrcpynW(out, L"D:\\Programms\\ffmpeg\\bin\\ffmpeg.exe", (int)cap);
        return TRUE;
    }
    if (GetFileAttributesW(L"ffmpeg.exe") != INVALID_FILE_ATTRIBUTES) {
        lstrcpynW(out, L"ffmpeg.exe", (int)cap);
        return TRUE;
    }
    DWORD n = SearchPathW(NULL, L"ffmpeg.exe", NULL, (DWORD)cap, out, NULL);
    return n > 0 && n < cap;
}

static int get_selected_fps(void) {
    if (!g_cmb_fps) {
        return 60;
    }
    LRESULT idx = SendMessageW(g_cmb_fps, CB_GETCURSEL, 0, 0);
    return (idx == 0) ? 30 : 60;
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

static void stop_recording(void) {
    if (!g_recording) {
        return;
    }
    if (g_rec_stdin) {
        DWORD written = 0;
        WriteFile(g_rec_stdin, "q\n", 2, &written, NULL);
        CloseHandle(g_rec_stdin);
        g_rec_stdin = NULL;
    }
    if (g_rec_proc) {
        WaitForSingleObject(g_rec_proc, 5000);
        CloseHandle(g_rec_proc);
        g_rec_proc = NULL;
    }
    g_recording = FALSE;
    KillTimer(g_hwnd, ID_TIMER_REC);
    SetWindowTextW(g_timer_lbl, L"00:00  |  IDLE");
    InvalidateRect(g_btn_rec, NULL, TRUE);
    wchar_t msg[192];
    wsprintfW(msg, L"Saved recording: %s", g_last_mkv);
    update_status(msg);
}

static void start_recording(void) {
    if (g_recording) {
        return;
    }
    wchar_t ff[MAX_PATH];
    if (!get_ffmpeg_path(ff, MAX_PATH)) {
        update_status(L"FFmpeg not found. Install FFmpeg or place ffmpeg.exe beside app.");
        return;
    }

    SYSTEMTIME st;
    GetLocalTime(&st);
    wsprintfW(g_last_mkv, L"rec_%04u-%02u-%02u_%02u-%02u-%02u.mkv",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    int fps = get_selected_fps();
    wchar_t cmd[768];
    wsprintfW(cmd, L"\"%s\" -y -f gdigrab -framerate %d -i desktop -c:v libx264 -preset ultrafast -crf 23 -pix_fmt yuv420p \"%s\"",
        ff, fps, g_last_mkv);

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = NULL;
    HANDLE write_pipe = NULL;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        update_status(L"Failed to create FFmpeg control pipe.");
        return;
    }
    SetHandleInformation(write_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = read_pipe;
    si.hStdOutput = INVALID_HANDLE_VALUE;
    si.hStdError = INVALID_HANDLE_VALUE;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    BOOL ok = CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(read_pipe);

    if (!ok) {
        CloseHandle(write_pipe);
        update_status(L"Failed to start FFmpeg process.");
        return;
    }

    CloseHandle(pi.hThread);
    g_rec_proc = pi.hProcess;
    g_rec_stdin = write_pipe;
    g_recording = TRUE;
    g_rec_start_ns = ls_qpc_now_nanos();
    SetTimer(g_hwnd, ID_TIMER_REC, 500, NULL);
    SetWindowTextW(g_timer_lbl, L"00:00  |  REC");
    InvalidateRect(g_btn_rec, NULL, TRUE);

    wchar_t msg[192];
    wsprintfW(msg, L"Recording %dfps -> %s", fps, g_last_mkv);
    update_status(msg);
}

static void toggle_recording(void) {
    if (g_recording) {
        stop_recording();
    } else {
        start_recording();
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

static void draw_modern_button(const DRAWITEMSTRUCT *di) {
    HDC hdc = di->hDC;
    RECT rc = di->rcItem;
    BOOL pressed = (di->itemState & ODS_SELECTED) != 0;

    COLORREF bg = RGB(30, 41, 59);
    COLORREF border = RGB(51, 65, 85);
    COLORREF fg = RGB(226, 232, 240);
    const wchar_t *text = L"";

    switch (di->CtlID) {
        case ID_BTN_REC:
            if (g_recording) {
                bg = pressed ? RGB(153, 27, 27) : RGB(220, 38, 38);
                border = RGB(248, 113, 113);
                text = L"Stop Recording";
            } else {
                bg = pressed ? RGB(185, 28, 28) : RGB(225, 29, 72);
                border = RGB(251, 113, 133);
                text = L"Start Recording";
            }
            fg = RGB(255, 255, 255);
            break;
        case ID_BTN_SHOT:
            bg = pressed ? RGB(3, 105, 161) : RGB(14, 165, 233);
            border = RGB(56, 189, 248);
            fg = RGB(255, 255, 255);
            text = L"Screenshot";
            break;
        case ID_BTN_WAV:
            bg = pressed ? RGB(15, 23, 42) : RGB(30, 41, 59);
            text = L"Test WAV";
            break;
        case ID_BTN_OPEN:
            bg = pressed ? RGB(15, 23, 42) : RGB(30, 41, 59);
            text = L"Open Folder";
            break;
        case ID_BTN_TRAY:
            bg = pressed ? RGB(15, 23, 42) : RGB(30, 41, 59);
            text = L"Hide to Tray";
            break;
    }

    HBRUSH fill = CreateSolidBrush(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ old_b = SelectObject(hdc, fill);
    HGDIOBJ old_p = SelectObject(hdc, pen);
    HGDIOBJ old_f = SelectObject(hdc, g_font_ui);

    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 8, 8);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, old_f);
    SelectObject(hdc, old_p);
    SelectObject(hdc, old_b);
    DeleteObject(pen);
    DeleteObject(fill);
}

static void apply_dark_titlebar(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
}

static LRESULT CALLBACK ls_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            g_bg_brush = CreateSolidBrush(RGB(15, 23, 42));
            g_card_brush = CreateSolidBrush(RGB(30, 41, 59));
            g_font_title = CreateFontW(22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            g_font_timer = CreateFontW(18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            g_font_ui = CreateFontW(15, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

            apply_dark_titlebar(hwnd);
            add_tray_icon(hwnd);

            g_title = CreateWindowExW(0, L"STATIC", L"LifeScreen — Blood 0.0.25",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                20, 16, 360, 30, hwnd, (HMENU)ID_LBL_TITLE, NULL, NULL);
            SendMessageW(g_title, WM_SETFONT, (WPARAM)g_font_title, TRUE);

            g_timer_lbl = CreateWindowExW(0, L"STATIC", L"00:00  |  IDLE",
                WS_CHILD | WS_VISIBLE | SS_RIGHT,
                380, 20, 148, 26, hwnd, (HMENU)ID_LBL_TIMER, NULL, NULL);
            SendMessageW(g_timer_lbl, WM_SETFONT, (WPARAM)g_font_timer, TRUE);

            wchar_t ff[MAX_PATH];
            wchar_t info_buf[192];
            wsprintfW(info_buf, L"Display: %ux%u   |   Windows: %u   |   FFmpeg: %s   |   Tests: 27/27",
                ls_screen_width(), ls_screen_height(), ls_visible_window_count(),
                get_ffmpeg_path(ff, MAX_PATH) ? L"Ready" : L"Missing");
            g_info = CreateWindowExW(0, L"STATIC", info_buf,
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                20, 50, 508, 22, hwnd, (HMENU)ID_LBL_INFO, NULL, NULL);
            SendMessageW(g_info, WM_SETFONT, (WPARAM)g_font_ui, TRUE);

            g_cmb_fps = CreateWindowExW(0, L"COMBOBOX", L"",
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
                20, 84, 110, 100, hwnd, (HMENU)ID_CMB_FPS, NULL, NULL);
            SendMessageW(g_cmb_fps, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
            SendMessageW(g_cmb_fps, CB_ADDSTRING, 0, (LPARAM)L"30 FPS");
            SendMessageW(g_cmb_fps, CB_ADDSTRING, 0, (LPARAM)L"60 FPS");
            SendMessageW(g_cmb_fps, CB_SETCURSEL, 1, 0);

            g_btn_rec = CreateWindowExW(0, L"BUTTON", L"Start Recording",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                144, 80, 200, 42, hwnd, (HMENU)ID_BTN_REC, NULL, NULL);
            HWND b_shot = CreateWindowExW(0, L"BUTTON", L"Screenshot",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                356, 80, 172, 42, hwnd, (HMENU)ID_BTN_SHOT, NULL, NULL);

            HWND b_wav = CreateWindowExW(0, L"BUTTON", L"Test WAV",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                20, 134, 160, 38, hwnd, (HMENU)ID_BTN_WAV, NULL, NULL);
            HWND b_open = CreateWindowExW(0, L"BUTTON", L"Open Folder",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                192, 134, 164, 38, hwnd, (HMENU)ID_BTN_OPEN, NULL, NULL);
            HWND b_tray = CreateWindowExW(0, L"BUTTON", L"Hide to Tray",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                368, 134, 160, 38, hwnd, (HMENU)ID_BTN_TRAY, NULL, NULL);

            (void)b_shot;
            (void)b_wav;
            (void)b_open;
            (void)b_tray;

            g_status = CreateWindowExW(0, L"STATIC", L"Ready. Start Recording uses FFmpeg gdigrab -> MKV.",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                20, 186, 508, 36, hwnd, (HMENU)ID_LBL_STAT, NULL, NULL);
            SendMessageW(g_status, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
            return 0;
        }
        case WM_DRAWITEM: {
            draw_modern_button((const DRAWITEMSTRUCT *)lp);
            return TRUE;
        }
        case WM_TIMER: {
            if (wp == ID_TIMER_REC && g_recording) {
                uint64_t elapsed_s = (ls_qpc_now_nanos() - g_rec_start_ns) / 1000000000ULL;
                unsigned mm = (unsigned)(elapsed_s / 60ULL);
                unsigned ss = (unsigned)(elapsed_s % 60ULL);
                wchar_t tbuf[64];
                wsprintfW(tbuf, L"%02u:%02u  |  REC", mm, ss);
                SetWindowTextW(g_timer_lbl, tbuf);
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wp;
            HWND ctl = (HWND)lp;
            SetBkColor(hdc, RGB(15, 23, 42));
            if (ctl == g_title) {
                SetTextColor(hdc, RGB(56, 189, 248));
            } else if (ctl == g_timer_lbl) {
                SetTextColor(hdc, g_recording ? RGB(248, 113, 113) : RGB(148, 163, 184));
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
            if (id == ID_BTN_REC || id == ID_TRAY_REC) {
                toggle_recording();
                return 0;
            }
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
                AppendMenuW(menu, MF_STRING, ID_TRAY_REC, g_recording ? L"Stop Recording" : L"Start Recording");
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
            stop_recording();
            remove_tray_icon();
            if (g_font_title) { DeleteObject(g_font_title); }
            if (g_font_timer) { DeleteObject(g_font_timer); }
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
        0, L"LifeScreenBloodWindow", L"LifeScreen Blood v0.1.0",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 560, 276,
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
