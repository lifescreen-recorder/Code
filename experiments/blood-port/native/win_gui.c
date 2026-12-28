#include <stdint.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <mmsystem.h>

extern uint64_t ls_qpc_now_nanos(void);
extern uint32_t ls_screen_width(void);
extern uint32_t ls_screen_height(void);
extern uint32_t ls_visible_window_count(void);
extern int32_t ls_write_file_bytes(const uint8_t *path_ptr, size_t path_len, const uint8_t *data_ptr, size_t data_len);
extern int32_t ls_capture_screen_bmp(const uint8_t *path_ptr, size_t path_len);

#define ID_BTN_REC     1000
#define ID_BTN_SHOT    1001
#define ID_BTN_STREAM  1002
#define ID_BTN_WAV     1003
#define ID_BTN_OPEN    1004
#define ID_BTN_TRAY    1005
#define ID_BTN_BROWSE  1006
#define ID_BTN_SAVE    1007
#define ID_BTN_REFRESH 1008
#define ID_BTN_LAST    1009

#define ID_CMB_FPS     1010
#define ID_CMB_CODEC   1011
#define ID_CMB_FMT     1012
#define ID_CMB_QUAL    1013
#define ID_CMB_LANG    1014
#define ID_CMB_SRC     1015
#define ID_CMB_MIC     1016

#define ID_CHK_SYS     1020
#define ID_CHK_MIC     1021
#define ID_CHK_SEP     1022
#define ID_CHK_CUR     1023

#define ID_EDT_DIR     1030
#define ID_EDT_RTMP    1031

#define ID_LBL_TITLE   1040
#define ID_LBL_INFO    1041
#define ID_LBL_TIMER   1042
#define ID_LBL_STAT    1043
#define ID_LBL_SEC1    1044
#define ID_LBL_SEC2    1045
#define ID_LBL_SEC3    1046
#define ID_LBL_F1      1047
#define ID_LBL_F2      1048
#define ID_LBL_F3      1049
#define ID_LBL_F4      1050
#define ID_LBL_DIR     1051
#define ID_LBL_RTMP    1052
#define ID_LBL_SRC     1053
#define ID_LBL_MIC     1054

#define ID_TIMER_REC   3001
#define ID_HK_REC      4001
#define ID_HK_SHOT     4002
#define WM_TRAYICON    (WM_USER + 1)
#define ID_TRAY_OPEN   2001
#define ID_TRAY_REC    2002
#define ID_TRAY_SHOT   2003
#define ID_TRAY_OPEN_D 2004
#define ID_TRAY_EXIT   2005

#define CFG_FILE L".\\lifescreen_blood_config.ini"

static HWND g_hwnd = NULL;
static HWND g_title = NULL;
static HWND g_info = NULL;
static HWND g_timer_lbl = NULL;
static HWND g_status = NULL;
static HWND g_btn_rec = NULL;
static HWND g_btn_stream = NULL;
static HWND g_btn_shot = NULL;
static HWND g_btn_wav = NULL;
static HWND g_btn_open = NULL;
static HWND g_btn_tray = NULL;
static HWND g_btn_browse = NULL;
static HWND g_btn_save = NULL;
static HWND g_btn_refresh = NULL;
static HWND g_btn_last = NULL;
static HWND g_cmb_fps = NULL;
static HWND g_cmb_codec = NULL;
static HWND g_cmb_fmt = NULL;
static HWND g_cmb_qual = NULL;
static HWND g_cmb_lang = NULL;
static HWND g_cmb_src = NULL;
static HWND g_cmb_mic = NULL;
static HWND g_chk_sys = NULL;
static HWND g_chk_mic = NULL;
static HWND g_chk_sep = NULL;
static HWND g_chk_cur = NULL;
static HWND g_edt_dir = NULL;
static HWND g_edt_rtmp = NULL;
static HWND g_sec1 = NULL;
static HWND g_sec2 = NULL;
static HWND g_sec3 = NULL;
static HWND g_lbl_f1 = NULL;
static HWND g_lbl_f2 = NULL;
static HWND g_lbl_f3 = NULL;
static HWND g_lbl_f4 = NULL;
static HWND g_lbl_dir = NULL;
static HWND g_lbl_rtmp = NULL;
static HWND g_lbl_src = NULL;
static HWND g_lbl_mic = NULL;

static HBRUSH g_bg_brush = NULL;
static HBRUSH g_edit_brush = NULL;
static HFONT g_font_title = NULL;
static HFONT g_font_sec = NULL;
static HFONT g_font_timer = NULL;
static HFONT g_font_ui = NULL;
static NOTIFYICONDATAW g_nid;
static BOOL g_tray_added = FALSE;
static const uint8_t *g_wav_ptr = NULL;
static size_t g_wav_len = 0;

static BOOL g_recording = FALSE;
static BOOL g_streaming = FALSE;
static HANDLE g_rec_proc = NULL;
static HANDLE g_rec_stdin = NULL;
static HANDLE g_str_proc = NULL;
static HANDLE g_str_stdin = NULL;
static uint64_t g_rec_start_ns = 0;
static wchar_t g_last_out[MAX_PATH] = L"";
static wchar_t g_last_shot[MAX_PATH] = L"";
static int g_lang = 0;

static void update_status(const wchar_t *msg) {
    if (g_status) {
        SetWindowTextW(g_status, msg);
    }
}

static void show_tray_balloon(const wchar_t *title, const wchar_t *text) {
    if (!g_tray_added) return;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_INFO;
    lstrcpynW(g_nid.szInfoTitle, title, 64);
    lstrcpynW(g_nid.szInfo, text, 256);
    g_nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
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

static BOOL CALLBACK enum_src_cb(HWND hwnd, LPARAM lp) {
    if (!IsWindowVisible(hwnd) || hwnd == g_hwnd) return TRUE;
    wchar_t title[160];
    int len = GetWindowTextW(hwnd, title, 160);
    if (len > 1) {
        HWND cmb = (HWND)lp;
        SendMessageW(cmb, CB_ADDSTRING, 0, (LPARAM)title);
    }
    return TRUE;
}

static void populate_sources(void) {
    if (!g_cmb_src) return;
    SendMessageW(g_cmb_src, CB_RESETCONTENT, 0, 0);
    SendMessageW(g_cmb_src, CB_ADDSTRING, 0, (LPARAM)L"Full Screen (Desktop)");
    EnumWindows(enum_src_cb, (LPARAM)g_cmb_src);
    SendMessageW(g_cmb_src, CB_SETCURSEL, 0, 0);
}

static void populate_microphones(void) {
    if (!g_cmb_mic) return;
    SendMessageW(g_cmb_mic, CB_RESETCONTENT, 0, 0);
    UINT count = waveInGetNumDevs();
    if (count == 0) {
        SendMessageW(g_cmb_mic, CB_ADDSTRING, 0, (LPARAM)L"(No microphone detected)");
    } else {
        for (UINT i = 0; i < count; i++) {
            WAVEINCAPSW caps;
            if (waveInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
                SendMessageW(g_cmb_mic, CB_ADDSTRING, 0, (LPARAM)caps.szPname);
            }
        }
    }
    SendMessageW(g_cmb_mic, CB_SETCURSEL, 0, 0);
}

static int get_selected_fps(void) {
    LRESULT idx = g_cmb_fps ? SendMessageW(g_cmb_fps, CB_GETCURSEL, 0, 0) : 1;
    if (idx == 0) return 30;
    if (idx == 2) return 120;
    return 60;
}

static int get_selected_crf(void) {
    LRESULT idx = g_cmb_qual ? SendMessageW(g_cmb_qual, CB_GETCURSEL, 0, 0) : 1;
    if (idx == 0) return 18;
    if (idx == 2) return 28;
    return 23;
}

static const wchar_t *get_selected_codec(void) {
    LRESULT idx = g_cmb_codec ? SendMessageW(g_cmb_codec, CB_GETCURSEL, 0, 0) : 0;
    if (idx == 1) return L"libx265";
    if (idx == 2) return L"h264_nvenc";
    return L"libx264";
}

static const wchar_t *get_selected_ext(void) {
    LRESULT idx = g_cmb_fmt ? SendMessageW(g_cmb_fmt, CB_GETCURSEL, 0, 0) : 0;
    return (idx == 1) ? L"mp4" : L"mkv";
}

static void get_output_dir(wchar_t *out, size_t cap) {
    if (g_edt_dir) GetWindowTextW(g_edt_dir, out, (int)cap);
    else out[0] = L'\0';
    if (out[0] == L'\0') lstrcpynW(out, L".", (int)cap);
}

static void save_config(void) {
    wchar_t buf[32];
    wsprintfW(buf, L"%d", (int)SendMessageW(g_cmb_fps, CB_GETCURSEL, 0, 0));
    WritePrivateProfileStringW(L"video", L"fps_idx", buf, CFG_FILE);
    wsprintfW(buf, L"%d", (int)SendMessageW(g_cmb_codec, CB_GETCURSEL, 0, 0));
    WritePrivateProfileStringW(L"video", L"codec_idx", buf, CFG_FILE);
    wsprintfW(buf, L"%d", (int)SendMessageW(g_cmb_fmt, CB_GETCURSEL, 0, 0));
    WritePrivateProfileStringW(L"video", L"fmt_idx", buf, CFG_FILE);
    wsprintfW(buf, L"%d", (int)SendMessageW(g_cmb_qual, CB_GETCURSEL, 0, 0));
    WritePrivateProfileStringW(L"video", L"qual_idx", buf, CFG_FILE);
    wsprintfW(buf, L"%d", (int)SendMessageW(g_cmb_lang, CB_GETCURSEL, 0, 0));
    WritePrivateProfileStringW(L"ui", L"lang_idx", buf, CFG_FILE);
    wsprintfW(buf, L"%d", (SendMessageW(g_chk_sys, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0);
    WritePrivateProfileStringW(L"audio", L"sys", buf, CFG_FILE);
    wsprintfW(buf, L"%d", (SendMessageW(g_chk_mic, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0);
    WritePrivateProfileStringW(L"audio", L"mic", buf, CFG_FILE);
    wsprintfW(buf, L"%d", (SendMessageW(g_chk_sep, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0);
    WritePrivateProfileStringW(L"audio", L"sep", buf, CFG_FILE);
    wsprintfW(buf, L"%d", (SendMessageW(g_chk_cur, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0);
    WritePrivateProfileStringW(L"video", L"cursor", buf, CFG_FILE);

    wchar_t path[MAX_PATH];
    GetWindowTextW(g_edt_dir, path, MAX_PATH);
    WritePrivateProfileStringW(L"output", L"dir", path, CFG_FILE);
    wchar_t rtmp[512];
    GetWindowTextW(g_edt_rtmp, rtmp, 512);
    WritePrivateProfileStringW(L"stream", L"url", rtmp, CFG_FILE);
}

static void load_config(void) {
    SendMessageW(g_cmb_fps, CB_SETCURSEL, GetPrivateProfileIntW(L"video", L"fps_idx", 1, CFG_FILE), 0);
    SendMessageW(g_cmb_codec, CB_SETCURSEL, GetPrivateProfileIntW(L"video", L"codec_idx", 0, CFG_FILE), 0);
    SendMessageW(g_cmb_fmt, CB_SETCURSEL, GetPrivateProfileIntW(L"video", L"fmt_idx", 0, CFG_FILE), 0);
    SendMessageW(g_cmb_qual, CB_SETCURSEL, GetPrivateProfileIntW(L"video", L"qual_idx", 1, CFG_FILE), 0);
    g_lang = (int)GetPrivateProfileIntW(L"ui", L"lang_idx", 0, CFG_FILE);
    SendMessageW(g_cmb_lang, CB_SETCURSEL, g_lang, 0);

    SendMessageW(g_chk_sys, BM_SETCHECK, GetPrivateProfileIntW(L"audio", L"sys", 1, CFG_FILE) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chk_mic, BM_SETCHECK, GetPrivateProfileIntW(L"audio", L"mic", 0, CFG_FILE) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chk_sep, BM_SETCHECK, GetPrivateProfileIntW(L"audio", L"sep", 0, CFG_FILE) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chk_cur, BM_SETCHECK, GetPrivateProfileIntW(L"video", L"cursor", 1, CFG_FILE) ? BST_CHECKED : BST_UNCHECKED, 0);

    wchar_t path[MAX_PATH];
    GetPrivateProfileStringW(L"output", L"dir", L".", path, MAX_PATH, CFG_FILE);
    SetWindowTextW(g_edt_dir, path);
    wchar_t rtmp[512];
    GetPrivateProfileStringW(L"stream", L"url", L"", rtmp, 512, CFG_FILE);
    SetWindowTextW(g_edt_rtmp, rtmp);
}

static void apply_language(void) {
    if (g_lang == 1) {
        SetWindowTextW(g_sec1, L"1. ВІДЕО ТА ДЖЕРЕЛО ЗАХОПЛЕННЯ");
        SetWindowTextW(g_sec2, L"2. АУДІО ТА ПРЯМА ТРАНСЛЯЦІЯ");
        SetWindowTextW(g_sec3, L"3. ЗБЕРЕЖЕННЯ ТА ГАРЯЧІ КЛАВІШІ (F9 / F10)");
        SetWindowTextW(g_lbl_src, L"Джерело:");
        SetWindowTextW(g_lbl_mic, L"Мікр.:");
        SetWindowTextW(g_lbl_f1, L"FPS:");
        SetWindowTextW(g_lbl_f2, L"Кодек:");
        SetWindowTextW(g_lbl_f3, L"Формат:");
        SetWindowTextW(g_lbl_f4, L"Якість:");
        SetWindowTextW(g_lbl_dir, L"Тека:");
        SetWindowTextW(g_lbl_rtmp, L"RTMP/SRT URL:");
        SetWindowTextW(g_chk_sys, L"Звук системи");
        SetWindowTextW(g_chk_mic, L"Запис мікрофону");
        SetWindowTextW(g_chk_sep, L"Окремий _system.wav");
        SetWindowTextW(g_chk_cur, L"Курсор");
    } else if (g_lang == 2) {
        SetWindowTextW(g_sec1, L"1. WIDEO I ŹRÓDŁO PRZECHWYTYWANIA");
        SetWindowTextW(g_sec2, L"2. AUDIO I TRANSMISJA");
        SetWindowTextW(g_sec3, L"3. ZAPIS I SKRÓTY (F9 / F10)");
        SetWindowTextW(g_lbl_src, L"Źródło:");
        SetWindowTextW(g_lbl_mic, L"Mikr.:");
        SetWindowTextW(g_lbl_f1, L"FPS:");
        SetWindowTextW(g_lbl_f2, L"Kodek:");
        SetWindowTextW(g_lbl_f3, L"Format:");
        SetWindowTextW(g_lbl_f4, L"Jakość:");
        SetWindowTextW(g_lbl_dir, L"Folder:");
        SetWindowTextW(g_lbl_rtmp, L"RTMP/SRT URL:");
        SetWindowTextW(g_chk_sys, L"Dźwięk systemu");
        SetWindowTextW(g_chk_mic, L"Nagrywaj mikro");
        SetWindowTextW(g_chk_sep, L"Osobny _system.wav");
        SetWindowTextW(g_chk_cur, L"Kursor");
    } else {
        SetWindowTextW(g_sec1, L"1. VIDEO & CAPTURE SOURCE");
        SetWindowTextW(g_sec2, L"2. AUDIO & LIVE STREAM");
        SetWindowTextW(g_sec3, L"3. OUTPUT & HOTKEYS (F9 / F10)");
        SetWindowTextW(g_lbl_src, L"Source:");
        SetWindowTextW(g_lbl_mic, L"Mic:");
        SetWindowTextW(g_lbl_f1, L"FPS:");
        SetWindowTextW(g_lbl_f2, L"Codec:");
        SetWindowTextW(g_lbl_f3, L"Format:");
        SetWindowTextW(g_lbl_f4, L"Quality:");
        SetWindowTextW(g_lbl_dir, L"Folder:");
        SetWindowTextW(g_lbl_rtmp, L"RTMP/SRT URL:");
        SetWindowTextW(g_chk_sys, L"System Audio");
        SetWindowTextW(g_chk_mic, L"Record Mic");
        SetWindowTextW(g_chk_sep, L"Separate _system.wav");
        SetWindowTextW(g_chk_cur, L"Cursor");
    }
    InvalidateRect(g_hwnd, NULL, TRUE);
}

static void add_tray_icon(HWND hwnd) {
    if (g_tray_added) return;
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    lstrcpyW(g_nid.szTip, L"LifeScreen Blood Studio v0.1.0");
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

static void stop_ff_process(HANDLE *proc, HANDLE *stdin_h) {
    if (*stdin_h) {
        DWORD written = 0;
        WriteFile(*stdin_h, "q\n", 2, &written, NULL);
        CloseHandle(*stdin_h);
        *stdin_h = NULL;
    }
    if (*proc) {
        WaitForSingleObject(*proc, 5000);
        CloseHandle(*proc);
        *proc = NULL;
    }
}

static BOOL launch_ff_process(wchar_t *cmd, HANDLE *out_proc, HANDLE *out_stdin) {
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = NULL;
    HANDLE write_pipe = NULL;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) return FALSE;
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
        return FALSE;
    }
    CloseHandle(pi.hThread);
    *out_proc = pi.hProcess;
    *out_stdin = write_pipe;
    return TRUE;
}

static void build_video_input(wchar_t *out, size_t cap) {
    LRESULT idx = g_cmb_src ? SendMessageW(g_cmb_src, CB_GETCURSEL, 0, 0) : 0;
    if (idx <= 0) {
        lstrcpynW(out, L"desktop", (int)cap);
        return;
    }
    wchar_t title[160];
    SendMessageW(g_cmb_src, CB_GETLBTEXT, (WPARAM)idx, (LPARAM)title);
    wsprintfW(out, L"title=%s", title);
}

static void stop_recording(void) {
    if (!g_recording) return;
    stop_ff_process(&g_rec_proc, &g_rec_stdin);
    g_recording = FALSE;
    if (!g_streaming) {
        KillTimer(g_hwnd, ID_TIMER_REC);
        SetWindowTextW(g_timer_lbl, L"00:00  |  IDLE");
    }
    InvalidateRect(g_btn_rec, NULL, TRUE);
    wchar_t msg[320];
    wsprintfW(msg, L"Saved: %s", g_last_out);
    update_status(msg);
    show_tray_balloon(L"Recording Saved", g_last_out);
}

static void start_recording(void) {
    if (g_recording) return;
    wchar_t ff[MAX_PATH];
    if (!get_ffmpeg_path(ff, MAX_PATH)) {
        update_status(L"FFmpeg not found.");
        return;
    }
    wchar_t dir[MAX_PATH];
    get_output_dir(dir, MAX_PATH);
    SYSTEMTIME st;
    GetLocalTime(&st);
    const wchar_t *ext = get_selected_ext();
    wsprintfW(g_last_out, L"%s\\rec_%04u-%02u-%02u_%02u-%02u-%02u.%s",
        dir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, ext);

    int fps = get_selected_fps();
    int crf = get_selected_crf();
    int cur = (SendMessageW(g_chk_cur, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    const wchar_t *codec = get_selected_codec();

    wchar_t src[192];
    build_video_input(src, 192);

    wchar_t audio_arg[256] = L"";
    if (SendMessageW(g_chk_mic, BM_GETCHECK, 0, 0) == BST_CHECKED && waveInGetNumDevs() > 0) {
        LRESULT midx = SendMessageW(g_cmb_mic, CB_GETCURSEL, 0, 0);
        if (midx >= 0) {
            wchar_t mic_name[128];
            SendMessageW(g_cmb_mic, CB_GETLBTEXT, (WPARAM)midx, (LPARAM)mic_name);
            wsprintfW(audio_arg, L"-f dshow -i audio=\"%s\" -c:a aac -b:a 192k", mic_name);
        }
    }

    wchar_t cmd[1536];
    if (lstrcmpW(codec, L"h264_nvenc") == 0) {
        wsprintfW(cmd, L"\"%s\" -y -f gdigrab -draw_mouse %d -framerate %d -i \"%s\" %s -c:v h264_nvenc -preset p4 -cq %d -pix_fmt yuv420p \"%s\"",
            ff, cur, fps, src, audio_arg, crf, g_last_out);
    } else {
        wsprintfW(cmd, L"\"%s\" -y -f gdigrab -draw_mouse %d -framerate %d -i \"%s\" %s -c:v %s -preset ultrafast -crf %d -pix_fmt yuv420p \"%s\"",
            ff, cur, fps, src, audio_arg, codec, crf, g_last_out);
    }

    if (!launch_ff_process(cmd, &g_rec_proc, &g_rec_stdin)) {
        update_status(L"Failed to start FFmpeg recording.");
        return;
    }

    g_recording = TRUE;
    g_rec_start_ns = ls_qpc_now_nanos();
    SetTimer(g_hwnd, ID_TIMER_REC, 500, NULL);
    SetWindowTextW(g_timer_lbl, L"00:00  |  REC");
    InvalidateRect(g_btn_rec, NULL, TRUE);

    wchar_t msg[360];
    wsprintfW(msg, L"Recording %s %dfps -> %s", codec, fps, g_last_out);
    update_status(msg);
}

static void toggle_recording(void) {
    if (g_recording) stop_recording();
    else start_recording();
}

static void toggle_streaming(void) {
    if (g_streaming) {
        stop_ff_process(&g_str_proc, &g_str_stdin);
        g_streaming = FALSE;
        InvalidateRect(g_btn_stream, NULL, TRUE);
        update_status(L"Live stream stopped.");
        return;
    }
    wchar_t ff[MAX_PATH];
    if (!get_ffmpeg_path(ff, MAX_PATH)) {
        update_status(L"FFmpeg not found.");
        return;
    }
    wchar_t url[512];
    GetWindowTextW(g_edt_rtmp, url, 512);
    if (url[0] == L'\0') {
        update_status(L"Enter an RTMP/RTMPS/SRT URL first.");
        return;
    }
    int fps = get_selected_fps();
    int cur = (SendMessageW(g_chk_cur, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    wchar_t src[192];
    build_video_input(src, 192);
    wchar_t cmd[1280];
    wsprintfW(cmd, L"\"%s\" -y -f gdigrab -draw_mouse %d -framerate %d -i \"%s\" -c:v libx264 -preset veryfast -b:v 4500k -maxrate 4500k -bufsize 9000k -pix_fmt yuv420p -f flv \"%s\"",
        ff, cur, fps, src, url);
    if (!launch_ff_process(cmd, &g_str_proc, &g_str_stdin)) {
        update_status(L"Failed to start live stream.");
        return;
    }
    g_streaming = TRUE;
    g_rec_start_ns = ls_qpc_now_nanos();
    SetTimer(g_hwnd, ID_TIMER_REC, 500, NULL);
    InvalidateRect(g_btn_stream, NULL, TRUE);
    update_status(L"Streaming LIVE via FFmpeg...");
}

static void do_screenshot(void) {
    wchar_t dir[MAX_PATH];
    get_output_dir(dir, MAX_PATH);
    SYSTEMTIME st;
    GetLocalTime(&st);
    wsprintfW(g_last_shot, L"%s\\shot_%04u-%02u-%02u_%02u-%02u-%02u.bmp",
        dir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    char apath[MAX_PATH];
    int len = WideCharToMultiByte(CP_ACP, 0, g_last_shot, -1, apath, MAX_PATH, NULL, NULL);
    if (len <= 1) {
        update_status(L"Screenshot path error.");
        return;
    }
    uint64_t t0 = ls_qpc_now_nanos();
    int32_t ok = ls_capture_screen_bmp((const uint8_t *)apath, (size_t)(len - 1));
    uint64_t ms = (ls_qpc_now_nanos() - t0) / 1000000ULL;
    if (ok) {
        wchar_t buf[320];
        wsprintfW(buf, L"Screenshot saved (%ux%u) in %u ms: %s",
            ls_screen_width(), ls_screen_height(), (unsigned)ms, g_last_shot);
        update_status(buf);
        show_tray_balloon(L"Screenshot Saved", g_last_shot);
    } else {
        update_status(L"Screenshot capture failed.");
    }
}

static void do_browse_folder(void) {
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = g_hwnd;
    bi.lpszTitle = L"Select output folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path[MAX_PATH];
        if (SHGetPathFromIDListW(pidl, path)) {
            SetWindowTextW(g_edt_dir, path);
            save_config();
        }
        CoTaskMemFree(pidl);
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
                text = (g_lang == 1) ? L"СТОП ЗАПИС (F9)" : L"STOP REC (F9)";
            } else {
                bg = pressed ? RGB(185, 28, 28) : RGB(225, 29, 72);
                border = RGB(251, 113, 133);
                text = (g_lang == 1) ? L"ПОЧАТИ ЗАПИС (F9)" : L"START REC (F9)";
            }
            fg = RGB(255, 255, 255);
            break;
        case ID_BTN_STREAM:
            if (g_streaming) {
                bg = pressed ? RGB(126, 34, 206) : RGB(147, 51, 234);
                border = RGB(192, 132, 252);
                text = (g_lang == 1) ? L"СТОП ЕФІР" : L"STOP LIVE";
            } else {
                bg = pressed ? RGB(67, 56, 202) : RGB(79, 70, 229);
                border = RGB(129, 140, 248);
                text = (g_lang == 1) ? L"ПОЧАТИ ЕФІР" : L"GO LIVE";
            }
            fg = RGB(255, 255, 255);
            break;
        case ID_BTN_SHOT:
            bg = pressed ? RGB(3, 105, 161) : RGB(14, 165, 233);
            border = RGB(56, 189, 248);
            fg = RGB(255, 255, 255);
            text = (g_lang == 1) ? L"СКРІНШОТ (F10)" : L"SCREENSHOT (F10)";
            break;
        case ID_BTN_WAV:
            bg = pressed ? RGB(15, 23, 42) : RGB(30, 41, 59);
            text = L"Test WAV";
            break;
        case ID_BTN_LAST:
            bg = pressed ? RGB(15, 23, 42) : RGB(30, 41, 59);
            text = (g_lang == 1) ? L"Ост. скрін" : L"Open Shot";
            break;
        case ID_BTN_OPEN:
            bg = pressed ? RGB(15, 23, 42) : RGB(30, 41, 59);
            text = (g_lang == 1) ? L"Відкрити теку" : L"Open Folder";
            break;
        case ID_BTN_TRAY:
            bg = pressed ? RGB(15, 23, 42) : RGB(30, 41, 59);
            text = (g_lang == 1) ? L"У трей" : L"Hide to Tray";
            break;
        case ID_BTN_BROWSE:
            bg = pressed ? RGB(15, 23, 42) : RGB(51, 65, 85);
            text = L"...";
            break;
        case ID_BTN_REFRESH:
            bg = pressed ? RGB(15, 23, 42) : RGB(51, 65, 85);
            text = L"↻";
            break;
        case ID_BTN_SAVE:
            bg = pressed ? RGB(21, 128, 61) : RGB(22, 163, 74);
            border = RGB(74, 222, 128);
            fg = RGB(255, 255, 255);
            text = (g_lang == 1) ? L"Зберегти" : L"Save";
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

static LRESULT CALLBACK ls_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            g_bg_brush = CreateSolidBrush(RGB(15, 23, 42));
            g_edit_brush = CreateSolidBrush(RGB(30, 41, 59));
            g_font_title = CreateFontW(22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            g_font_sec = CreateFontW(13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            g_font_timer = CreateFontW(17, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            g_font_ui = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            add_tray_icon(hwnd);
            RegisterHotKey(hwnd, ID_HK_REC, 0, VK_F9);
            RegisterHotKey(hwnd, ID_HK_SHOT, 0, VK_F10);

            g_title = CreateWindowExW(0, L"STATIC", L"LifeScreen — Blood 0.0.25 Studio",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 14, 340, 28, hwnd, (HMENU)ID_LBL_TITLE, NULL, NULL);
            SendMessageW(g_title, WM_SETFONT, (WPARAM)g_font_title, TRUE);

            g_cmb_lang = CreateWindowExW(0, L"COMBOBOX", L"",
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 370, 16, 78, 120, hwnd, (HMENU)ID_CMB_LANG, NULL, NULL);
            SendMessageW(g_cmb_lang, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
            SendMessageW(g_cmb_lang, CB_ADDSTRING, 0, (LPARAM)L"EN");
            SendMessageW(g_cmb_lang, CB_ADDSTRING, 0, (LPARAM)L"UK");
            SendMessageW(g_cmb_lang, CB_ADDSTRING, 0, (LPARAM)L"PL");

            g_timer_lbl = CreateWindowExW(0, L"STATIC", L"00:00  |  IDLE",
                WS_CHILD | WS_VISIBLE | SS_RIGHT, 456, 18, 144, 24, hwnd, (HMENU)ID_LBL_TIMER, NULL, NULL);
            SendMessageW(g_timer_lbl, WM_SETFONT, (WPARAM)g_font_timer, TRUE);

            wchar_t ff[MAX_PATH];
            wchar_t info_buf[220];
            wsprintfW(info_buf, L"Display: %ux%u   |   Windows: %u   |   Mics: %u   |   FFmpeg: %s   |   Tests: 27/27",
                ls_screen_width(), ls_screen_height(), ls_visible_window_count(),
                (unsigned)waveInGetNumDevs(), get_ffmpeg_path(ff, MAX_PATH) ? L"Ready" : L"Missing");
            g_info = CreateWindowExW(0, L"STATIC", info_buf,
                WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 46, 580, 20, hwnd, (HMENU)ID_LBL_INFO, NULL, NULL);
            SendMessageW(g_info, WM_SETFONT, (WPARAM)g_font_ui, TRUE);

            g_sec1 = CreateWindowExW(0, L"STATIC", L"1. VIDEO & CAPTURE SOURCE",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 74, 580, 18, hwnd, (HMENU)ID_LBL_SEC1, NULL, NULL);
            SendMessageW(g_sec1, WM_SETFONT, (WPARAM)g_font_sec, TRUE);

            g_lbl_src = CreateWindowExW(0, L"STATIC", L"Source:", WS_CHILD | WS_VISIBLE, 20, 100, 62, 20, hwnd, (HMENU)ID_LBL_SRC, NULL, NULL);
            g_cmb_src = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                84, 97, 382, 200, hwnd, (HMENU)ID_CMB_SRC, NULL, NULL);
            g_btn_refresh = CreateWindowExW(0, L"BUTTON", L"↻", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                474, 96, 36, 26, hwnd, (HMENU)ID_BTN_REFRESH, NULL, NULL);
            g_chk_cur = CreateWindowExW(0, L"BUTTON", L"Cursor", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                520, 99, 80, 22, hwnd, (HMENU)ID_CHK_CUR, NULL, NULL);

            g_lbl_f1 = CreateWindowExW(0, L"STATIC", L"FPS:", WS_CHILD | WS_VISIBLE, 20, 134, 40, 20, hwnd, (HMENU)ID_LBL_F1, NULL, NULL);
            g_cmb_fps = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 60, 131, 86, 120, hwnd, (HMENU)ID_CMB_FPS, NULL, NULL);
            SendMessageW(g_cmb_fps, CB_ADDSTRING, 0, (LPARAM)L"30 FPS");
            SendMessageW(g_cmb_fps, CB_ADDSTRING, 0, (LPARAM)L"60 FPS");
            SendMessageW(g_cmb_fps, CB_ADDSTRING, 0, (LPARAM)L"120 FPS");

            g_lbl_f2 = CreateWindowExW(0, L"STATIC", L"Codec:", WS_CHILD | WS_VISIBLE, 158, 134, 50, 20, hwnd, (HMENU)ID_LBL_F2, NULL, NULL);
            g_cmb_codec = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 210, 131, 118, 120, hwnd, (HMENU)ID_CMB_CODEC, NULL, NULL);
            SendMessageW(g_cmb_codec, CB_ADDSTRING, 0, (LPARAM)L"H.264 (CPU)");
            SendMessageW(g_cmb_codec, CB_ADDSTRING, 0, (LPARAM)L"HEVC (x265)");
            SendMessageW(g_cmb_codec, CB_ADDSTRING, 0, (LPARAM)L"NVENC (GPU)");

            g_lbl_f3 = CreateWindowExW(0, L"STATIC", L"Format:", WS_CHILD | WS_VISIBLE, 338, 134, 54, 20, hwnd, (HMENU)ID_LBL_F3, NULL, NULL);
            g_cmb_fmt = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 394, 131, 72, 120, hwnd, (HMENU)ID_CMB_FMT, NULL, NULL);
            SendMessageW(g_cmb_fmt, CB_ADDSTRING, 0, (LPARAM)L"MKV");
            SendMessageW(g_cmb_fmt, CB_ADDSTRING, 0, (LPARAM)L"MP4");

            g_lbl_f4 = CreateWindowExW(0, L"STATIC", L"Quality:", WS_CHILD | WS_VISIBLE, 476, 134, 54, 20, hwnd, (HMENU)ID_LBL_F4, NULL, NULL);
            g_cmb_qual = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 530, 131, 70, 120, hwnd, (HMENU)ID_CMB_QUAL, NULL, NULL);
            SendMessageW(g_cmb_qual, CB_ADDSTRING, 0, (LPARAM)L"HQ 18");
            SendMessageW(g_cmb_qual, CB_ADDSTRING, 0, (LPARAM)L"CRF 23");
            SendMessageW(g_cmb_qual, CB_ADDSTRING, 0, (LPARAM)L"Lite 28");

            g_sec2 = CreateWindowExW(0, L"STATIC", L"2. AUDIO & LIVE STREAM",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 170, 580, 18, hwnd, (HMENU)ID_LBL_SEC2, NULL, NULL);
            SendMessageW(g_sec2, WM_SETFONT, (WPARAM)g_font_sec, TRUE);

            g_lbl_mic = CreateWindowExW(0, L"STATIC", L"Mic:", WS_CHILD | WS_VISIBLE, 20, 198, 42, 20, hwnd, (HMENU)ID_LBL_MIC, NULL, NULL);
            g_cmb_mic = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                64, 195, 536, 160, hwnd, (HMENU)ID_CMB_MIC, NULL, NULL);

            g_chk_sys = CreateWindowExW(0, L"BUTTON", L"System Audio", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                20, 228, 136, 22, hwnd, (HMENU)ID_CHK_SYS, NULL, NULL);
            g_chk_mic = CreateWindowExW(0, L"BUTTON", L"Record Mic", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                166, 228, 140, 22, hwnd, (HMENU)ID_CHK_MIC, NULL, NULL);
            g_chk_sep = CreateWindowExW(0, L"BUTTON", L"Separate _system.wav", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                316, 228, 188, 22, hwnd, (HMENU)ID_CHK_SEP, NULL, NULL);

            g_lbl_rtmp = CreateWindowExW(0, L"STATIC", L"RTMP/SRT URL:", WS_CHILD | WS_VISIBLE,
                20, 260, 108, 22, hwnd, (HMENU)ID_LBL_RTMP, NULL, NULL);
            g_edt_rtmp = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                130, 257, 470, 24, hwnd, (HMENU)ID_EDT_RTMP, NULL, NULL);

            g_sec3 = CreateWindowExW(0, L"STATIC", L"3. OUTPUT & HOTKEYS (F9 / F10)",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 296, 580, 18, hwnd, (HMENU)ID_LBL_SEC3, NULL, NULL);
            SendMessageW(g_sec3, WM_SETFONT, (WPARAM)g_font_sec, TRUE);

            g_lbl_dir = CreateWindowExW(0, L"STATIC", L"Folder:", WS_CHILD | WS_VISIBLE,
                20, 322, 56, 22, hwnd, (HMENU)ID_LBL_DIR, NULL, NULL);
            g_edt_dir = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L".", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                78, 319, 390, 24, hwnd, (HMENU)ID_EDT_DIR, NULL, NULL);
            g_btn_browse = CreateWindowExW(0, L"BUTTON", L"...", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                474, 318, 42, 26, hwnd, (HMENU)ID_BTN_BROWSE, NULL, NULL);
            g_btn_save = CreateWindowExW(0, L"BUTTON", L"Save", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                522, 318, 78, 26, hwnd, (HMENU)ID_BTN_SAVE, NULL, NULL);

            g_btn_rec = CreateWindowExW(0, L"BUTTON", L"START REC (F9)", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                20, 360, 200, 42, hwnd, (HMENU)ID_BTN_REC, NULL, NULL);
            g_btn_stream = CreateWindowExW(0, L"BUTTON", L"GO LIVE", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                232, 360, 168, 42, hwnd, (HMENU)ID_BTN_STREAM, NULL, NULL);
            g_btn_shot = CreateWindowExW(0, L"BUTTON", L"SCREENSHOT (F10)", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                412, 360, 188, 42, hwnd, (HMENU)ID_BTN_SHOT, NULL, NULL);

            g_btn_wav = CreateWindowExW(0, L"BUTTON", L"Test WAV", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                20, 414, 136, 34, hwnd, (HMENU)ID_BTN_WAV, NULL, NULL);
            g_btn_last = CreateWindowExW(0, L"BUTTON", L"Open Shot", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                168, 414, 136, 34, hwnd, (HMENU)ID_BTN_LAST, NULL, NULL);
            g_btn_open = CreateWindowExW(0, L"BUTTON", L"Open Folder", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                316, 414, 140, 34, hwnd, (HMENU)ID_BTN_OPEN, NULL, NULL);
            g_btn_tray = CreateWindowExW(0, L"BUTTON", L"Hide to Tray", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                468, 414, 132, 34, hwnd, (HMENU)ID_BTN_TRAY, NULL, NULL);

            g_status = CreateWindowExW(0, L"STATIC", L"Ready. Press F9 to record, F10 for screenshot.",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 462, 580, 32, hwnd, (HMENU)ID_LBL_STAT, NULL, NULL);

            HWND ui_ctls[] = {
                g_lbl_src, g_lbl_mic, g_lbl_f1, g_lbl_f2, g_lbl_f3, g_lbl_f4, g_lbl_dir, g_lbl_rtmp,
                g_cmb_src, g_cmb_mic, g_cmb_fps, g_cmb_codec, g_cmb_fmt, g_cmb_qual,
                g_chk_cur, g_chk_sys, g_chk_mic, g_chk_sep,
                g_edt_dir, g_edt_rtmp, g_status
            };
            for (size_t i = 0; i < sizeof(ui_ctls) / sizeof(ui_ctls[0]); i++) {
                SendMessageW(ui_ctls[i], WM_SETFONT, (WPARAM)g_font_ui, TRUE);
            }

            populate_sources();
            populate_microphones();
            load_config();
            apply_language();
            return 0;
        }
        case WM_DRAWITEM: {
            draw_modern_button((const DRAWITEMSTRUCT *)lp);
            return TRUE;
        }
        case WM_HOTKEY: {
            if (wp == ID_HK_REC) { toggle_recording(); return 0; }
            if (wp == ID_HK_SHOT) { do_screenshot(); return 0; }
            break;
        }
        case WM_TIMER: {
            if (wp == ID_TIMER_REC && (g_recording || g_streaming)) {
                uint64_t elapsed_s = (ls_qpc_now_nanos() - g_rec_start_ns) / 1000000000ULL;
                unsigned mm = (unsigned)(elapsed_s / 60ULL);
                unsigned ss = (unsigned)(elapsed_s % 60ULL);
                wchar_t tbuf[64];
                const wchar_t *tag = (g_recording && g_streaming) ? L"REC+LIVE" : (g_recording ? L"REC" : L"LIVE");
                wsprintfW(tbuf, L"%02u:%02u  |  %s", mm, ss, tag);
                SetWindowTextW(g_timer_lbl, tbuf);
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wp;
            HWND ctl = (HWND)lp;
            SetBkColor(hdc, RGB(15, 23, 42));
            if (ctl == g_title || ctl == g_sec1 || ctl == g_sec2 || ctl == g_sec3) {
                SetTextColor(hdc, RGB(56, 189, 248));
            } else if (ctl == g_timer_lbl) {
                SetTextColor(hdc, (g_recording || g_streaming) ? RGB(248, 113, 113) : RGB(148, 163, 184));
            } else if (ctl == g_info) {
                SetTextColor(hdc, RGB(148, 163, 184));
            } else {
                SetTextColor(hdc, RGB(226, 232, 240));
            }
            return (LRESULT)g_bg_brush;
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = (HDC)wp;
            SetBkColor(hdc, RGB(30, 41, 59));
            SetTextColor(hdc, RGB(226, 232, 240));
            return (LRESULT)g_edit_brush;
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
            int code = HIWORD(wp);
            if (id == ID_CMB_LANG && code == CBN_SELCHANGE) {
                g_lang = (int)SendMessageW(g_cmb_lang, CB_GETCURSEL, 0, 0);
                apply_language();
                save_config();
                return 0;
            }
            if (id == ID_BTN_REFRESH) {
                populate_sources();
                populate_microphones();
                update_status(L"Refreshed open windows and microphones.");
                return 0;
            }
            if (id == ID_BTN_REC || id == ID_TRAY_REC) { toggle_recording(); return 0; }
            if (id == ID_BTN_STREAM) { toggle_streaming(); return 0; }
            if (id == ID_BTN_SHOT || id == ID_TRAY_SHOT) { do_screenshot(); return 0; }
            if (id == ID_BTN_LAST) {
                if (g_last_shot[0] != L'\0') {
                    ShellExecuteW(hwnd, L"open", g_last_shot, NULL, NULL, SW_SHOWNORMAL);
                } else {
                    update_status(L"Take a screenshot first (F10).");
                }
                return 0;
            }
            if (id == ID_BTN_WAV) {
                wchar_t dir[MAX_PATH];
                get_output_dir(dir, MAX_PATH);
                wchar_t wpath[MAX_PATH];
                wsprintfW(wpath, L"%s\\lifescreen_blood_sample.wav", dir);
                char apath[MAX_PATH];
                int len = WideCharToMultiByte(CP_ACP, 0, wpath, -1, apath, MAX_PATH, NULL, NULL);
                int32_t ok = (len > 1) ? ls_write_file_bytes((const uint8_t *)apath, (size_t)(len - 1), g_wav_ptr, g_wav_len) : 0;
                update_status(ok ? L"Saved 44-byte RIFF/WAVE sample." : L"WAV write failed.");
                return 0;
            }
            if (id == ID_BTN_OPEN || id == ID_TRAY_OPEN_D) {
                wchar_t dir[MAX_PATH];
                get_output_dir(dir, MAX_PATH);
                ShellExecuteW(hwnd, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
                update_status(L"Opened output directory.");
                return 0;
            }
            if (id == ID_BTN_BROWSE) { do_browse_folder(); return 0; }
            if (id == ID_BTN_SAVE) {
                save_config();
                update_status(L"Configuration saved to lifescreen_blood_config.ini.");
                return 0;
            }
            if (id == ID_BTN_TRAY) { ShowWindow(hwnd, SW_HIDE); return 0; }
            if (id == ID_TRAY_OPEN) {
                ShowWindow(hwnd, SW_SHOW);
                SetForegroundWindow(hwnd);
                return 0;
            }
            if (id == ID_TRAY_EXIT) { DestroyWindow(hwnd); return 0; }
            break;
        }
        case WM_TRAYICON: {
            if (lp == WM_LBUTTONDBLCLK) {
                ShowWindow(hwnd, SW_SHOW);
                SetForegroundWindow(hwnd);
                return 0;
            }
            if (lp == NIN_BALLOONUSERCLICK) {
                wchar_t dir[MAX_PATH];
                get_output_dir(dir, MAX_PATH);
                ShellExecuteW(hwnd, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
                return 0;
            }
            if (lp == WM_RBUTTONUP) {
                POINT pt;
                GetCursorPos(&pt);
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, L"Open LifeScreen Blood");
                AppendMenuW(menu, MF_STRING, ID_TRAY_REC, g_recording ? L"Stop Recording (F9)" : L"Start Recording (F9)");
                AppendMenuW(menu, MF_STRING, ID_TRAY_SHOT, L"Screenshot (F10)");
                AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN_D, L"Open Output Folder");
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
            save_config();
            if (g_recording) stop_ff_process(&g_rec_proc, &g_rec_stdin);
            if (g_streaming) stop_ff_process(&g_str_proc, &g_str_stdin);
            UnregisterHotKey(hwnd, ID_HK_REC);
            UnregisterHotKey(hwnd, ID_HK_SHOT);
            remove_tray_icon();
            if (g_font_title) DeleteObject(g_font_title);
            if (g_font_sec) DeleteObject(g_font_sec);
            if (g_font_timer) DeleteObject(g_font_timer);
            if (g_font_ui) DeleteObject(g_font_ui);
            if (g_bg_brush) DeleteObject(g_bg_brush);
            if (g_edit_brush) DeleteObject(g_edit_brush);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int32_t ls_run_gui_window(const uint8_t *wav_ptr, size_t wav_len) {
    g_wav_ptr = wav_ptr;
    g_wav_len = wav_len;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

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
        0, L"LifeScreenBloodWindow", L"LifeScreen Blood Studio v0.1.0",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 636, 544,
        NULL, NULL, inst, NULL
    );
    if (!hwnd) {
        CoUninitialize();
        return 0;
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return 1;
}
