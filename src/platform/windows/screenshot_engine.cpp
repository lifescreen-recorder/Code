#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <wincodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "screenshot_engine.h"

#define MAX_ANNOTATIONS 128
#define MAX_STROKE_PTS 512

struct ShotPoint {
    float x;
    float y;
};

struct ShotAnnotation {
    int tool;
    uint32_t color;
    float thickness;
    float x0, y0, x1, y1;
    int pt_count;
    ShotPoint pts[MAX_STROKE_PTS];
};

static uint8_t* g_origPixels = NULL;
static uint8_t* g_workPixels = NULL;
static int g_shotW = 0;
static int g_shotH = 0;
static bool g_dirty = false;

static ScreenshotFilterConfig g_filters = { 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0 };

static ShotAnnotation g_annots[MAX_ANNOTATIONS];
static int g_annotCount = 0;
static bool g_drawing = false;

static ID3D11Texture2D* g_shotTex = NULL;
static ID3D11ShaderResourceView* g_shotSrv = NULL;
static int g_texW = 0;
static int g_texH = 0;

static inline uint8_t clamp_u8(float v) {
    if (v < 0.0f) return 0;
    if (v > 255.0f) return 255;
    return (uint8_t)(v + 0.5f);
}

static void release_dx_preview(void) {
    if (g_shotSrv) { g_shotSrv->Release(); g_shotSrv = NULL; }
    if (g_shotTex) { g_shotTex->Release(); g_shotTex = NULL; }
    g_texW = 0;
    g_texH = 0;
}

void screenshot_engine_shutdown(void) {
    release_dx_preview();
    if (g_origPixels) { free(g_origPixels); g_origPixels = NULL; }
    if (g_workPixels) { free(g_workPixels); g_workPixels = NULL; }
    g_shotW = 0;
    g_shotH = 0;
    g_annotCount = 0;
    g_drawing = false;
    g_dirty = false;
}

static bool capture_rect_bgra(int x, int y, int w, int h) {
    if (w < 4 || h < 4) return false;
    if (w > 7680) w = 7680;
    if (h > 4320) h = 4320;

    HDC hScreen = GetDC(NULL);
    if (!hScreen) return false;
    HDC hMem = CreateCompatibleDC(hScreen);
    if (!hMem) { ReleaseDC(NULL, hScreen); return false; }

    BITMAPINFO bmi;
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* dibBits = NULL;
    HBITMAP hBmp = CreateDIBSection(hScreen, &bmi, DIB_RGB_COLORS, &dibBits, NULL, 0);
    if (!hBmp || !dibBits) {
        if (hBmp) DeleteObject(hBmp);
        DeleteDC(hMem);
        ReleaseDC(NULL, hScreen);
        return false;
    }

    HGDIOBJ oldObj = SelectObject(hMem, hBmp);
    BitBlt(hMem, 0, 0, w, h, hScreen, x, y, SRCCOPY | CAPTUREBLT);
    SelectObject(hMem, oldObj);

    size_t byte_count = (size_t)w * (size_t)h * 4u;
    uint8_t* new_orig = (uint8_t*)malloc(byte_count);
    uint8_t* new_work = (uint8_t*)malloc(byte_count);
    if (!new_orig || !new_work) {
        if (new_orig) free(new_orig);
        if (new_work) free(new_work);
        DeleteObject(hBmp);
        DeleteDC(hMem);
        ReleaseDC(NULL, hScreen);
        return false;
    }

    memcpy(new_orig, dibBits, byte_count);
    for (size_t i = 3; i < byte_count; i += 4) new_orig[i] = 255;
    memcpy(new_work, new_orig, byte_count);

    DeleteObject(hBmp);
    DeleteDC(hMem);
    ReleaseDC(NULL, hScreen);

    if (g_origPixels) free(g_origPixels);
    if (g_workPixels) free(g_workPixels);
    g_origPixels = new_orig;
    g_workPixels = new_work;
    g_shotW = w;
    g_shotH = h;
    g_annotCount = 0;
    g_drawing = false;
    g_dirty = true;
    return true;
}

bool screenshot_capture_fullscreen(void) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) {
        vx = 0; vy = 0;
        vw = GetSystemMetrics(SM_CXSCREEN);
        vh = GetSystemMetrics(SM_CYSCREEN);
    }
    return capture_rect_bgra(vx, vy, vw, vh);
}

struct SnipState {
    bool active;
    bool accepted;
    bool dragging;
    int x0, y0, x1, y1;
};

static SnipState g_snip = { false, false, false, 0, 0, 0, 0 };

static LRESULT CALLBACK SnipWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                g_snip.accepted = false;
                g_snip.active = false;
                DestroyWindow(hWnd);
                return 0;
            }
            break;
        case WM_RBUTTONDOWN:
            g_snip.accepted = false;
            g_snip.active = false;
            DestroyWindow(hWnd);
            return 0;
        case WM_LBUTTONDOWN:
            g_snip.dragging = true;
            g_snip.x0 = (short)LOWORD(lParam);
            g_snip.y0 = (short)HIWORD(lParam);
            g_snip.x1 = g_snip.x0;
            g_snip.y1 = g_snip.y0;
            SetCapture(hWnd);
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;
        case WM_MOUSEMOVE:
            if (g_snip.dragging) {
                g_snip.x1 = (short)LOWORD(lParam);
                g_snip.y1 = (short)HIWORD(lParam);
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (g_snip.dragging) {
                ReleaseCapture();
                g_snip.dragging = false;
                g_snip.x1 = (short)LOWORD(lParam);
                g_snip.y1 = (short)HIWORD(lParam);
                int rw = abs(g_snip.x1 - g_snip.x0);
                int rh = abs(g_snip.y1 - g_snip.y0);
                g_snip.accepted = (rw >= 8 && rh >= 8);
                g_snip.active = false;
                DestroyWindow(hWnd);
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            HBRUSH dimBrush = CreateSolidBrush(RGB(12, 16, 24));
            FillRect(hdc, &rc, dimBrush);
            DeleteObject(dimBrush);
            if (g_snip.dragging) {
                int lx = g_snip.x0 < g_snip.x1 ? g_snip.x0 : g_snip.x1;
                int ty = g_snip.y0 < g_snip.y1 ? g_snip.y0 : g_snip.y1;
                int rx = g_snip.x0 > g_snip.x1 ? g_snip.x0 : g_snip.x1;
                int by = g_snip.y0 > g_snip.y1 ? g_snip.y0 : g_snip.y1;
                RECT sel = { lx, ty, rx, by };
                HBRUSH clearBrush = CreateSolidBrush(RGB(255, 0, 255));
                FillRect(hdc, &sel, clearBrush);
                DeleteObject(clearBrush);
                HPEN borderPen = CreatePen(PS_SOLID, 2, RGB(56, 189, 248));
                HGDIOBJ oldPen = SelectObject(hdc, borderPen);
                HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
                Rectangle(hdc, lx, ty, rx, by);
                SelectObject(hdc, oldBr);
                SelectObject(hdc, oldPen);
                DeleteObject(borderPen);
            }
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            g_snip.active = false;
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

bool screenshot_capture_region_interactive(HWND owner) {
    bool was_visible = (owner && IsWindowVisible(owner));
    if (was_visible) {
        ShowWindow(owner, SW_HIDE);
        Sleep(160);
    }

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) {
        vx = 0; vy = 0;
        vw = GetSystemMetrics(SM_CXSCREEN);
        vh = GetSystemMetrics(SM_CYSCREEN);
    }

    static bool s_reg = false;
    HINSTANCE hInst = GetModuleHandleW(NULL);
    if (!s_reg) {
        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SnipWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32515));
        wc.lpszClassName = L"LifeScreenSnipOverlay";
        RegisterClassExW(&wc);
        s_reg = true;
    }

    ZeroMemory(&g_snip, sizeof(g_snip));
    g_snip.active = true;

    HWND hSnip = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        L"LifeScreenSnipOverlay", L"Snip",
        WS_POPUP,
        vx, vy, vw, vh,
        NULL, NULL, hInst, NULL
    );

    bool ok = false;
    if (hSnip) {
        SetLayeredWindowAttributes(hSnip, RGB(255, 0, 255), 115, LWA_ALPHA | LWA_COLORKEY);
        ShowWindow(hSnip, SW_SHOW);
        UpdateWindow(hSnip);
        SetForegroundWindow(hSnip);

        MSG msg;
        while (g_snip.active && GetMessageW(&msg, NULL, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (g_snip.accepted) {
            Sleep(50);
            int lx = vx + (g_snip.x0 < g_snip.x1 ? g_snip.x0 : g_snip.x1);
            int ty = vy + (g_snip.y0 < g_snip.y1 ? g_snip.y0 : g_snip.y1);
            int rw = abs(g_snip.x1 - g_snip.x0);
            int rh = abs(g_snip.y1 - g_snip.y0);
            ok = capture_rect_bgra(lx, ty, rw, rh);
        }
    }

    if (was_visible) {
        ShowWindow(owner, SW_SHOW);
        SetForegroundWindow(owner);
    }
    return ok;
}

bool screenshot_has_image(void) { return g_origPixels != NULL && g_shotW > 0 && g_shotH > 0; }
int screenshot_get_width(void) { return g_shotW; }
int screenshot_get_height(void) { return g_shotH; }

void screenshot_set_filters(const ScreenshotFilterConfig* cfg) {
    if (!cfg) return;
    if (memcmp(&g_filters, cfg, sizeof(g_filters)) != 0) {
        g_filters = *cfg;
        g_dirty = true;
    }
}

void screenshot_mark_dirty(void) { g_dirty = true; }

void screenshot_begin_stroke(int tool, float x0, float y0, uint32_t rgba_color, float thickness) {
    if (!g_origPixels || g_annotCount >= MAX_ANNOTATIONS) return;
    ShotAnnotation* a = &g_annots[g_annotCount];
    a->tool = tool;
    a->color = rgba_color;
    a->thickness = thickness < 1.0f ? 1.0f : thickness;
    a->x0 = x0;
    a->y0 = y0;
    a->x1 = x0;
    a->y1 = y0;
    a->pt_count = 1;
    a->pts[0].x = x0;
    a->pts[0].y = y0;
    g_annotCount++;
    g_drawing = true;
    g_dirty = true;
}

void screenshot_update_stroke(float x1, float y1) {
    if (!g_drawing || g_annotCount <= 0) return;
    ShotAnnotation* a = &g_annots[g_annotCount - 1];
    a->x1 = x1;
    a->y1 = y1;
    if ((a->tool == 0 || a->tool == 1) && a->pt_count < MAX_STROKE_PTS) {
        float dx = x1 - a->pts[a->pt_count - 1].x;
        float dy = y1 - a->pts[a->pt_count - 1].y;
        if (dx * dx + dy * dy > 2.0f) {
            a->pts[a->pt_count].x = x1;
            a->pts[a->pt_count].y = y1;
            a->pt_count++;
        }
    }
    g_dirty = true;
}

void screenshot_end_stroke(void) {
    g_drawing = false;
    g_dirty = true;
}

void screenshot_undo_annotation(void) {
    if (g_annotCount > 0) {
        g_annotCount--;
        g_dirty = true;
    }
}

void screenshot_clear_annotations(void) {
    if (g_annotCount > 0) {
        g_annotCount = 0;
        g_dirty = true;
    }
}

int screenshot_get_annotation_count(void) { return g_annotCount; }

static inline void blend_pixel(int px, int py, uint8_t r, uint8_t g, uint8_t b, float alpha) {
    if (px < 0 || py < 0 || px >= g_shotW || py >= g_shotH || alpha <= 0.0f) return;
    uint8_t* p = g_workPixels + ((size_t)py * (size_t)g_shotW + (size_t)px) * 4u;
    float inv = 1.0f - alpha;
    p[0] = clamp_u8(p[0] * inv + b * alpha);
    p[1] = clamp_u8(p[1] * inv + g * alpha);
    p[2] = clamp_u8(p[2] * inv + r * alpha);
    p[3] = 255;
}

static void draw_disc(float cx, float cy, float rad, uint8_t r, uint8_t g, uint8_t b, float alpha) {
    int x0 = (int)floorf(cx - rad);
    int y0 = (int)floorf(cy - rad);
    int x1 = (int)ceilf(cx + rad);
    int y1 = (int)ceilf(cy + rad);
    float r2 = rad * rad;
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            float dx = (float)x - cx;
            float dy = (float)y - cy;
            if (dx * dx + dy * dy <= r2) {
                blend_pixel(x, y, r, g, b, alpha);
            }
        }
    }
}

static void draw_segment(float x0, float y0, float x1, float y1, float thick, uint8_t r, uint8_t g, uint8_t b, float alpha) {
    float dx = x1 - x0;
    float dy = y1 - y0;
    float dist = sqrtf(dx * dx + dy * dy);
    int steps = (int)(dist * 1.5f) + 1;
    float rad = thick * 0.5f;
    if (rad < 0.75f) rad = 0.75f;
    for (int i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        draw_disc(x0 + dx * t, y0 + dy * t, rad, r, g, b, alpha);
    }
}

static void apply_pixelate_box(int bx0, int by0, int bx1, int by1, int block_size) {
    if (bx0 > bx1) { int t = bx0; bx0 = bx1; bx1 = t; }
    if (by0 > by1) { int t = by0; by0 = by1; by1 = t; }
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 >= g_shotW) bx1 = g_shotW - 1;
    if (by1 >= g_shotH) by1 = g_shotH - 1;
    if (block_size < 4) block_size = 12;

    for (int y = by0; y <= by1; y += block_size) {
        int ey = (y + block_size - 1 <= by1) ? (y + block_size - 1) : by1;
        for (int x = bx0; x <= bx1; x += block_size) {
            int ex = (x + block_size - 1 <= bx1) ? (x + block_size - 1) : bx1;
            int sb = 0, sg = 0, sr = 0, cnt = 0;
            for (int py = y; py <= ey; py++) {
                for (int px = x; px <= ex; px++) {
                    uint8_t* p = g_workPixels + ((size_t)py * (size_t)g_shotW + (size_t)px) * 4u;
                    sb += p[0]; sg += p[1]; sr += p[2];
                    cnt++;
                }
            }
            if (cnt == 0) continue;
            uint8_t ab = (uint8_t)(sb / cnt);
            uint8_t ag = (uint8_t)(sg / cnt);
            uint8_t ar = (uint8_t)(sr / cnt);
            for (int py = y; py <= ey; py++) {
                for (int px = x; px <= ex; px++) {
                    uint8_t* p = g_workPixels + ((size_t)py * (size_t)g_shotW + (size_t)px) * 4u;
                    p[0] = ab; p[1] = ag; p[2] = ar; p[3] = 255;
                }
            }
        }
    }
}

static void render_work_buffer(void) {
    if (!g_origPixels || !g_workPixels || g_shotW <= 0 || g_shotH <= 0) return;
    int total = g_shotW * g_shotH;
    float bright = g_filters.brightness * 255.0f;
    float cont = g_filters.contrast;
    float sat = g_filters.saturation;
    float vig = g_filters.vignette;
    float inv_cx = 1.0f / (g_shotW * 0.5f);
    float inv_cy = 1.0f / (g_shotH * 0.5f);
    float hw = g_shotW * 0.5f;
    float hh = g_shotH * 0.5f;
    int preset = g_filters.color_preset;

    for (int y = 0; y < g_shotH; y++) {
        float dy = (y - hh) * inv_cy;
        for (int x = 0; x < g_shotW; x++) {
            size_t idx = ((size_t)y * (size_t)g_shotW + (size_t)x) * 4u;
            float b = (float)g_origPixels[idx + 0];
            float g = (float)g_origPixels[idx + 1];
            float r = (float)g_origPixels[idx + 2];

            r = (r - 128.0f) * cont + 128.0f + bright;
            g = (g - 128.0f) * cont + 128.0f + bright;
            b = (b - 128.0f) * cont + 128.0f + bright;

            float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            r = lum + (r - lum) * sat;
            g = lum + (g - lum) * sat;
            b = lum + (b - lum) * sat;

            if (preset == 1) {
                r *= 1.08f; g *= 1.02f; b *= 0.90f;
            } else if (preset == 2) {
                r *= 0.92f; g *= 1.02f; b *= 1.10f;
            } else if (preset == 3) {
                r = g = b = lum;
            } else if (preset == 4) {
                float nr = 0.393f * r + 0.769f * g + 0.189f * b;
                float ng = 0.349f * r + 0.686f * g + 0.168f * b;
                float nb = 0.272f * r + 0.534f * g + 0.131f * b;
                r = nr; g = ng; b = nb;
            } else if (preset == 5) {
                r = 255.0f - r; g = 255.0f - g; b = 255.0f - b;
            }

            if (vig > 0.001f) {
                float dx = (x - hw) * inv_cx;
                float d2 = dx * dx + dy * dy;
                float vf = 1.0f - vig * d2 * 0.45f;
                if (vf < 0.15f) vf = 0.15f;
                r *= vf; g *= vf; b *= vf;
            }

            g_workPixels[idx + 0] = clamp_u8(b);
            g_workPixels[idx + 1] = clamp_u8(g);
            g_workPixels[idx + 2] = clamp_u8(r);
            g_workPixels[idx + 3] = 255;
        }
    }

    if (g_filters.sharpness > 0.01f && g_shotW > 2 && g_shotH > 2) {
        size_t bytes = (size_t)total * 4u;
        uint8_t* tmp = (uint8_t*)malloc(bytes);
        if (tmp) {
            memcpy(tmp, g_workPixels, bytes);
            float amt = g_filters.sharpness * 1.4f;
            for (int y = 1; y < g_shotH - 1; y++) {
                for (int x = 1; x < g_shotW - 1; x++) {
                    size_t i = ((size_t)y * (size_t)g_shotW + (size_t)x) * 4u;
                    size_t up = i - (size_t)g_shotW * 4u;
                    size_t dn = i + (size_t)g_shotW * 4u;
                    for (int c = 0; c < 3; c++) {
                        float center = (float)tmp[i + c];
                        float avg = ((float)tmp[i - 4 + c] + (float)tmp[i + 4 + c] + (float)tmp[up + c] + (float)tmp[dn + c]) * 0.25f;
                        g_workPixels[i + c] = clamp_u8(center + (center - avg) * amt);
                    }
                }
            }
            free(tmp);
        }
    }

    for (int ai = 0; ai < g_annotCount; ai++) {
        const ShotAnnotation* a = &g_annots[ai];
        uint8_t r = (uint8_t)((a->color >> 24) & 0xFF);
        uint8_t g = (uint8_t)((a->color >> 16) & 0xFF);
        uint8_t b = (uint8_t)((a->color >> 8) & 0xFF);
        float alpha = ((float)(a->color & 0xFF)) / 255.0f;

        if (a->tool == 0 || a->tool == 1) {
            float use_alpha = (a->tool == 1) ? (alpha * 0.38f) : alpha;
            float use_thick = (a->tool == 1) ? (a->thickness * 3.0f) : a->thickness;
            if (a->pt_count == 1) {
                draw_disc(a->pts[0].x, a->pts[0].y, use_thick * 0.5f, r, g, b, use_alpha);
            } else {
                for (int k = 1; k < a->pt_count; k++) {
                    draw_segment(a->pts[k - 1].x, a->pts[k - 1].y, a->pts[k].x, a->pts[k].y, use_thick, r, g, b, use_alpha);
                }
            }
        } else if (a->tool == 2) {
            draw_segment(a->x0, a->y0, a->x1, a->y1, a->thickness, r, g, b, alpha);
        } else if (a->tool == 3) {
            draw_segment(a->x0, a->y0, a->x1, a->y1, a->thickness, r, g, b, alpha);
            float dx = a->x1 - a->x0;
            float dy = a->y1 - a->y0;
            float len = sqrtf(dx * dx + dy * dy);
            if (len > 4.0f) {
                float ux = dx / len;
                float uy = dy / len;
                float head = 12.0f + a->thickness * 2.2f;
                float ax1 = a->x1 - ux * head - uy * (head * 0.52f);
                float ay1 = a->y1 - uy * head + ux * (head * 0.52f);
                float ax2 = a->x1 - ux * head + uy * (head * 0.52f);
                float ay2 = a->y1 - uy * head - ux * (head * 0.52f);
                draw_segment(a->x1, a->y1, ax1, ay1, a->thickness, r, g, b, alpha);
                draw_segment(a->x1, a->y1, ax2, ay2, a->thickness, r, g, b, alpha);
            }
        } else if (a->tool == 4) {
            draw_segment(a->x0, a->y0, a->x1, a->y0, a->thickness, r, g, b, alpha);
            draw_segment(a->x1, a->y0, a->x1, a->y1, a->thickness, r, g, b, alpha);
            draw_segment(a->x1, a->y1, a->x0, a->y1, a->thickness, r, g, b, alpha);
            draw_segment(a->x0, a->y1, a->x0, a->y0, a->thickness, r, g, b, alpha);
        } else if (a->tool == 5) {
            int bs = (int)(a->thickness * 2.5f) + 6;
            apply_pixelate_box((int)a->x0, (int)a->y0, (int)a->x1, (int)a->y1, bs);
        }
    }
    g_dirty = false;
}

bool screenshot_get_dx11_preview(void* d3d_device, void* d3d_context, void** out_srv, int* out_w, int* out_h) {
    if (!out_srv || !out_w || !out_h) return false;
    *out_srv = NULL;
    *out_w = 0;
    *out_h = 0;
    if (!g_origPixels || !g_workPixels || !d3d_device || !d3d_context) return false;

    if (g_dirty) render_work_buffer();

    ID3D11Device* dev = (ID3D11Device*)d3d_device;
    ID3D11DeviceContext* ctx = (ID3D11DeviceContext*)d3d_context;

    if (!g_shotTex || g_texW != g_shotW || g_texH != g_shotH) {
        release_dx_preview();
        D3D11_TEXTURE2D_DESC td;
        ZeroMemory(&td, sizeof(td));
        td.Width = (UINT)g_shotW;
        td.Height = (UINT)g_shotH;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, NULL, &g_shotTex)) || !g_shotTex) return false;

        D3D11_SHADER_RESOURCE_VIEW_DESC sd;
        ZeroMemory(&sd, sizeof(sd));
        sd.Format = td.Format;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        if (FAILED(dev->CreateShaderResourceView(g_shotTex, &sd, &g_shotSrv)) || !g_shotSrv) {
            release_dx_preview();
            return false;
        }
        g_texW = g_shotW;
        g_texH = g_shotH;
        ctx->UpdateSubresource(g_shotTex, 0, NULL, g_workPixels, (UINT)(g_shotW * 4), 0);
    } else if (g_shotTex) {
        ctx->UpdateSubresource(g_shotTex, 0, NULL, g_workPixels, (UINT)(g_shotW * 4), 0);
    }

    *out_srv = g_shotSrv;
    *out_w = g_shotW;
    *out_h = g_shotH;
    return true;
}

bool screenshot_save_png(const char* output_dir_utf8, char* out_path_utf8, int max_path) {
    if (!g_origPixels || !g_workPixels || g_shotW <= 0 || g_shotH <= 0) return false;
    if (g_dirty) render_work_buffer();

    SYSTEMTIME st;
    GetLocalTime(&st);
    char full_utf8[512];
    if (output_dir_utf8 && output_dir_utf8[0] != '\0') {
        size_t len = strlen(output_dir_utf8);
        const char* sep = (output_dir_utf8[len - 1] == '\\' || output_dir_utf8[len - 1] == '/') ? "" : "\\";
        snprintf(full_utf8, sizeof(full_utf8), "%s%sLifeScreen_Shot_%04d%02d%02d_%02d%02d%02d.png",
            output_dir_utf8, sep, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    } else {
        snprintf(full_utf8, sizeof(full_utf8), "LifeScreen_Shot_%04d%02d%02d_%02d%02d%02d.png",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    }

    wchar_t wpath[512] = { 0 };
    MultiByteToWideChar(CP_UTF8, 0, full_utf8, -1, wpath, 511);

    HRESULT hrCom = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    bool did_com = SUCCEEDED(hrCom);

    bool ok = false;
    IWICImagingFactory* pFactory = NULL;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFactory))) && pFactory) {
        IWICStream* pStream = NULL;
        if (SUCCEEDED(pFactory->CreateStream(&pStream)) && pStream) {
            if (SUCCEEDED(pStream->InitializeFromFilename(wpath, GENERIC_WRITE))) {
                IWICBitmapEncoder* pEnc = NULL;
                if (SUCCEEDED(pFactory->CreateEncoder(GUID_ContainerFormatPng, NULL, &pEnc)) && pEnc) {
                    if (SUCCEEDED(pEnc->Initialize(pStream, WICBitmapEncoderNoCache))) {
                        IWICBitmapFrameEncode* pFrame = NULL;
                        if (SUCCEEDED(pEnc->CreateNewFrame(&pFrame, NULL)) && pFrame) {
                            if (SUCCEEDED(pFrame->Initialize(NULL))) {
                                pFrame->SetSize((UINT)g_shotW, (UINT)g_shotH);
                                WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
                                pFrame->SetPixelFormat(&fmt);
                                UINT stride = (UINT)(g_shotW * 4);
                                UINT total_bytes = stride * (UINT)g_shotH;
                                if (SUCCEEDED(pFrame->WritePixels((UINT)g_shotH, stride, total_bytes, g_workPixels)) &&
                                    SUCCEEDED(pFrame->Commit()) &&
                                    SUCCEEDED(pEnc->Commit())) {
                                    ok = true;
                                }
                            }
                            pFrame->Release();
                        }
                    }
                    pEnc->Release();
                }
            }
            pStream->Release();
        }
        pFactory->Release();
    }

    if (did_com) CoUninitialize();
    if (ok && out_path_utf8 && max_path > 0) {
        snprintf(out_path_utf8, (size_t)max_path, "%s", full_utf8);
    }
    return ok;
}

bool screenshot_copy_to_clipboard(HWND owner) {
    if (!g_origPixels || !g_workPixels || g_shotW <= 0 || g_shotH <= 0) return false;
    if (g_dirty) render_work_buffer();

    BITMAPINFO bmi;
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = g_shotW;
    bmi.bmiHeader.biHeight = -g_shotH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC hScreen = GetDC(NULL);
    if (!hScreen) return false;
    HBITMAP hBmp = CreateDIBitmap(hScreen, &bmi.bmiHeader, CBM_INIT, g_workPixels, &bmi, DIB_RGB_COLORS);
    ReleaseDC(NULL, hScreen);
    if (!hBmp) return false;

    bool ok = false;
    if (OpenClipboard(owner)) {
        EmptyClipboard();
        if (SetClipboardData(CF_BITMAP, hBmp)) {
            ok = true;
        }
        CloseClipboard();
    }
    if (!ok) DeleteObject(hBmp);
    return ok;
}
