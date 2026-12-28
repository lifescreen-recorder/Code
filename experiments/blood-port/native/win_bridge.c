#include <stdint.h>
#include <windows.h>

uint64_t ls_qpc_now_nanos(void) {
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
        if (freq.QuadPart == 0) {
            return 0;
        }
    }
    LARGE_INTEGER count;
    QueryPerformanceCounter(&count);
    double nanos = ((double)count.QuadPart * 1000000000.0) / (double)freq.QuadPart;
    return (uint64_t)nanos;
}

uint32_t ls_screen_width(void) {
    int w = GetSystemMetrics(SM_CXSCREEN);
    return w > 0 ? (uint32_t)w : 0u;
}

uint32_t ls_screen_height(void) {
    int h = GetSystemMetrics(SM_CYSCREEN);
    return h > 0 ? (uint32_t)h : 0u;
}

static BOOL CALLBACK ls_count_windows_cb(HWND hwnd, LPARAM lparam) {
    if (IsWindowVisible(hwnd)) {
        uint32_t *count = (uint32_t *)lparam;
        *count += 1;
    }
    return TRUE;
}

uint32_t ls_visible_window_count(void) {
    uint32_t count = 0;
    EnumWindows(ls_count_windows_cb, (LPARAM)&count);
    return count;
}

int32_t ls_write_file_bytes(const uint8_t *path_ptr, size_t path_len, const uint8_t *data_ptr, size_t data_len) {
    if (!path_ptr || path_len == 0 || path_len >= MAX_PATH) {
        return 0;
    }
    char path[MAX_PATH];
    for (size_t i = 0; i < path_len; i++) {
        path[i] = (char)path_ptr[i];
    }
    path[path_len] = '\0';

    HANDLE h = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    DWORD written = 0;
    BOOL ok = TRUE;
    if (data_ptr && data_len > 0) {
        ok = WriteFile(h, data_ptr, (DWORD)data_len, &written, NULL);
    }
    CloseHandle(h);
    return (ok && written == (DWORD)data_len) ? 1 : 0;
}

int32_t ls_capture_screen_bmp(const uint8_t *path_ptr, size_t path_len) {
    if (!path_ptr || path_len == 0 || path_len >= MAX_PATH) {
        return 0;
    }
    char path[MAX_PATH];
    for (size_t i = 0; i < path_len; i++) {
        path[i] = (char)path_ptr[i];
    }
    path[path_len] = '\0';

    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0) {
        return 0;
    }

    HDC hdc_screen = GetDC(NULL);
    if (!hdc_screen) {
        return 0;
    }
    HDC hdc_mem = CreateCompatibleDC(hdc_screen);
    if (!hdc_mem) {
        ReleaseDC(NULL, hdc_screen);
        return 0;
    }
    HBITMAP hbm = CreateCompatibleBitmap(hdc_screen, w, h);
    if (!hbm) {
        DeleteDC(hdc_mem);
        ReleaseDC(NULL, hdc_screen);
        return 0;
    }
    HGDIOBJ old = SelectObject(hdc_mem, hbm);
    BitBlt(hdc_mem, 0, 0, w, h, hdc_screen, 0, 0, SRCCOPY);
    SelectObject(hdc_mem, old);

    BITMAPINFOHEADER bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.biSize = sizeof(BITMAPINFOHEADER);
    bi.biWidth = w;
    bi.biHeight = h;
    bi.biPlanes = 1;
    bi.biBitCount = 24;
    bi.biCompression = BI_RGB;

    uint32_t row_size = (uint32_t)(((w * 24 + 31) / 32) * 4);
    uint32_t img_size = row_size * (uint32_t)h;
    uint8_t *pixels = (uint8_t *)HeapAlloc(GetProcessHeap(), 0, img_size);
    if (!pixels) {
        DeleteObject(hbm);
        DeleteDC(hdc_mem);
        ReleaseDC(NULL, hdc_screen);
        return 0;
    }

    int got = GetDIBits(hdc_mem, hbm, 0, (UINT)h, pixels, (BITMAPINFO *)&bi, DIB_RGB_COLORS);
    DeleteObject(hbm);
    DeleteDC(hdc_mem);
    ReleaseDC(NULL, hdc_screen);

    if (got == 0) {
        HeapFree(GetProcessHeap(), 0, pixels);
        return 0;
    }

    BITMAPFILEHEADER bf;
    ZeroMemory(&bf, sizeof(bf));
    bf.bfType = 0x4D42;
    bf.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bf.bfSize = bf.bfOffBits + img_size;

    HANDLE hf = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) {
        HeapFree(GetProcessHeap(), 0, pixels);
        return 0;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(hf, &bf, sizeof(bf), &written, NULL)
        && WriteFile(hf, &bi, sizeof(bi), &written, NULL)
        && WriteFile(hf, pixels, img_size, &written, NULL);
    CloseHandle(hf);
    HeapFree(GetProcessHeap(), 0, pixels);
    return ok ? 1 : 0;
}
