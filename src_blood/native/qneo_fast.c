#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <windows.h>

uint64_t qneo_qpc_now_ns(void) {
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
        if (freq.QuadPart == 0) return 0;
    }
    LARGE_INTEGER cnt;
    QueryPerformanceCounter(&cnt);
    return (uint64_t)(((double)cnt.QuadPart * 1000000000.0) / (double)freq.QuadPart);
}

uint32_t qneo_fast_screen_w(void) {
    int w = GetSystemMetrics(SM_CXSCREEN);
    return w > 0 ? (uint32_t)w : 1920u;
}

uint32_t qneo_fast_screen_h(void) {
    int h = GetSystemMetrics(SM_CYSCREEN);
    return h > 0 ? (uint32_t)h : 1080u;
}

uint64_t qneo_fast_diff_count(const uint8_t *prev, size_t prev_len, const uint8_t *curr, size_t curr_len) {
    size_t n = (prev_len < curr_len) ? prev_len : curr_len;
    uint64_t diff = 0;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t a = *(const uint64_t *)(prev + i);
        uint64_t b = *(const uint64_t *)(curr + i);
        if (a != b) {
            for (size_t k = 0; k < 8; k++) {
                if (prev[i + k] != curr[i + k]) diff++;
            }
        }
    }
    for (; i < n; i++) {
        if (prev[i] != curr[i]) diff++;
    }
    return diff;
}

uint64_t qneo_fast_bgra_to_y(const uint8_t *bgra, size_t bgra_len, uint8_t *out_y, size_t out_len) {
    size_t pixels = bgra_len / 4;
    if (pixels > out_len) pixels = out_len;
    for (size_t i = 0; i < pixels; i++) {
        uint32_t b = bgra[i * 4 + 0];
        uint32_t g = bgra[i * 4 + 1];
        uint32_t r = bgra[i * 4 + 2];
        out_y[i] = (uint8_t)((47u * r + 157u * g + 16u * b + 128u) >> 8);
    }
    return (uint64_t)pixels;
}

uint64_t qneo_fast_bgra_to_i420(const uint8_t *bgra, uint32_t w, uint32_t h, uint8_t *out_i420, size_t out_cap) {
    size_t y_size = (size_t)w * (size_t)h;
    size_t uv_w = w / 2;
    size_t uv_h = h / 2;
    size_t uv_size = uv_w * uv_h;
    if (y_size + uv_size * 2 > out_cap) return 0;

    uint8_t *y_plane = out_i420;
    uint8_t *u_plane = out_i420 + y_size;
    uint8_t *v_plane = out_i420 + y_size + uv_size;

    for (uint32_t y = 0; y < uv_h; y++) {
        const uint8_t *r0 = bgra + (size_t)(y * 2) * w * 4;
        const uint8_t *r1 = r0 + (size_t)w * 4;
        uint8_t *y0 = y_plane + (size_t)(y * 2) * w;
        uint8_t *y1 = y0 + w;
        uint8_t *urow = u_plane + (size_t)y * uv_w;
        uint8_t *vrow = v_plane + (size_t)y * uv_w;
        for (uint32_t x = 0; x < uv_w; x++) {
            size_t ox = (size_t)x * 8;
            int b00 = r0[ox + 0], g00 = r0[ox + 1], red00 = r0[ox + 2];
            int b01 = r0[ox + 4], g01 = r0[ox + 5], red01 = r0[ox + 6];
            int b10 = r1[ox + 0], g10 = r1[ox + 1], red10 = r1[ox + 2];
            int b11 = r1[ox + 4], g11 = r1[ox + 5], red11 = r1[ox + 6];

            y0[x * 2 + 0] = (uint8_t)(((66 * red00 + 129 * g00 + 25 * b00 + 128) >> 8) + 16);
            y0[x * 2 + 1] = (uint8_t)(((66 * red01 + 129 * g01 + 25 * b01 + 128) >> 8) + 16);
            y1[x * 2 + 0] = (uint8_t)(((66 * red10 + 129 * g10 + 25 * b10 + 128) >> 8) + 16);
            y1[x * 2 + 1] = (uint8_t)(((66 * red11 + 129 * g11 + 25 * b11 + 128) >> 8) + 16);

            int r = (red00 + red01 + red10 + red11) >> 2;
            int g = (g00 + g01 + g10 + g11) >> 2;
            int b = (b00 + b01 + b10 + b11) >> 2;
            urow[x] = (uint8_t)(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            vrow[x] = (uint8_t)(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
        }
    }
    return (uint64_t)(y_size + uv_size * 2);
}

static inline uint8_t clamp_u8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

uint64_t qneo_fast_i420_to_bgra(const uint8_t *i420, uint32_t w, uint32_t h, uint8_t *out_bgra, size_t out_cap) {
    size_t y_size = (size_t)w * (size_t)h;
    size_t uv_w = w / 2;
    size_t uv_size = uv_w * (h / 2);
    if (y_size * 4 > out_cap) return 0;

    const uint8_t *y_plane = i420;
    const uint8_t *u_plane = i420 + y_size;
    const uint8_t *v_plane = i420 + y_size + uv_size;

    for (uint32_t y = 0; y < h; y++) {
        size_t uvy = (size_t)(y / 2) * uv_w;
        uint8_t *dst = out_bgra + (size_t)y * w * 4;
        for (uint32_t x = 0; x < w; x++) {
            int c = (int)y_plane[(size_t)y * w + x] - 16;
            int d = (int)u_plane[uvy + x / 2] - 128;
            int e = (int)v_plane[uvy + x / 2] - 128;
            int r = (298 * c + 409 * e + 128) >> 8;
            int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
            int b = (298 * c + 516 * d + 128) >> 8;
            dst[x * 4 + 0] = clamp_u8(b);
            dst[x * 4 + 1] = clamp_u8(g);
            dst[x * 4 + 2] = clamp_u8(r);
            dst[x * 4 + 3] = 255;
        }
    }
    return (uint64_t)(y_size * 4);
}

uint32_t qneo_fast_psnr_x100(const uint8_t *a, const uint8_t *b, size_t len) {
    if (!a || !b || len == 0) return 9999;
    double sse = 0.0;
    for (size_t i = 0; i < len; i++) {
        double d = (double)a[i] - (double)b[i];
        sse += d * d;
    }
    double mse = sse / (double)len;
    if (mse < 1e-9) return 9999;
    double psnr = 10.0 * log10((255.0 * 255.0) / mse);
    return (uint32_t)(psnr * 100.0);
}

uint64_t qneo_fast_rle_encode(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap) {
    size_t i = 0;
    size_t o = 0;
    while (i < in_len && o + 2 <= out_cap) {
        uint8_t cur = in[i];
        size_t run = 1;
        while ((i + run) < in_len && run < 128 && in[i + run] == cur) {
            run++;
        }
        if (run >= 3) {
            out[o++] = (uint8_t)(128u + (run - 1));
            out[o++] = cur;
            i += run;
        } else {
            size_t lit = 0;
            while ((i + lit) < in_len && lit < 128) {
                size_t p = i + lit;
                if ((p + 2) < in_len && in[p] == in[p + 1] && in[p] == in[p + 2]) break;
                lit++;
            }
            if (lit == 0) lit = 1;
            if (o + 1 + lit > out_cap) break;
            out[o++] = (uint8_t)(lit - 1);
            memcpy(out + o, in + i, lit);
            o += lit;
            i += lit;
        }
    }
    return (uint64_t)o;
}

uint64_t qneo_fast_rle_decode(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap) {
    size_t i = 0;
    size_t o = 0;
    while (i < in_len && o < out_cap) {
        uint8_t hdr = in[i++];
        if (hdr >= 128) {
            if (i >= in_len) break;
            size_t count = (size_t)(hdr - 128) + 1;
            uint8_t val = in[i++];
            if (o + count > out_cap) count = out_cap - o;
            memset(out + o, val, count);
            o += count;
        } else {
            size_t count = (size_t)hdr + 1;
            if (o + count > out_cap) count = out_cap - o;
            if (i + count > in_len) count = in_len - i;
            memcpy(out + o, in + i, count);
            o += count;
            i += count;
        }
    }
    return (uint64_t)o;
}

uint64_t qneo_fast_tile_delta_encode(const uint8_t *prev, const uint8_t *curr, uint32_t w, uint32_t h, uint32_t tile, uint8_t *out, size_t out_cap, uint32_t *out_dirty) {
    uint32_t tx_cnt = (w + tile - 1) / tile;
    uint32_t ty_cnt = (h + tile - 1) / tile;
    size_t o = 4;
    uint32_t dirty = 0;
    if (out_cap < 8) return 0;

    uint8_t stack_tile[256];
    uint8_t stack_enc[544];
    int use_heap = (tile > 16);
    uint8_t *tile_buf = use_heap ? (uint8_t *)malloc((size_t)tile * tile) : stack_tile;
    uint8_t *enc_buf = use_heap ? (uint8_t *)malloc((size_t)tile * tile * 2 + 16) : stack_enc;
    size_t enc_cap = use_heap ? ((size_t)tile * tile * 2 + 16) : sizeof(stack_enc);
    if (!tile_buf || !enc_buf) {
        if (use_heap) { free(tile_buf); free(enc_buf); }
        return 0;
    }

    for (uint32_t ty = 0; ty < ty_cnt; ty++) {
        uint32_t y0 = ty * tile;
        uint32_t th = (y0 + tile <= h) ? tile : (h - y0);
        for (uint32_t tx = 0; tx < tx_cnt; tx++) {
            uint32_t x0 = tx * tile;
            uint32_t tw = (x0 + tile <= w) ? tile : (w - x0);
            int changed = 0;
            if (tw == 16) {
                for (uint32_t r = 0; r < th; r++) {
                    size_t off = (size_t)(y0 + r) * w + x0;
                    const uint64_t *pa = (const uint64_t *)(prev + off);
                    const uint64_t *pb = (const uint64_t *)(curr + off);
                    if (pa[0] != pb[0] || pa[1] != pb[1]) { changed = 1; break; }
                }
            } else if (tw == 8) {
                for (uint32_t r = 0; r < th; r++) {
                    size_t off = (size_t)(y0 + r) * w + x0;
                    if (*(const uint64_t *)(prev + off) != *(const uint64_t *)(curr + off)) { changed = 1; break; }
                }
            } else {
                for (uint32_t r = 0; r < th; r++) {
                    size_t off = (size_t)(y0 + r) * w + x0;
                    if (memcmp(prev + off, curr + off, tw) != 0) { changed = 1; break; }
                }
            }
            if (!changed) continue;
            dirty++;
            size_t tlen = 0;
            for (uint32_t r = 0; r < th; r++) {
                size_t off = (size_t)(y0 + r) * w + x0;
                uint8_t left = 0;
                for (uint32_t c = 0; c < tw; c++) {
                    uint8_t v = curr[off + c];
                    tile_buf[tlen++] = (uint8_t)(v - left);
                    left = v;
                }
            }
            size_t elen = (size_t)qneo_fast_rle_encode(tile_buf, tlen, enc_buf, enc_cap);
            if (o + 8 + elen > out_cap) {
                if (use_heap) { free(tile_buf); free(enc_buf); }
                return 0;
            }
            *(uint16_t *)(out + o) = (uint16_t)tx;
            *(uint16_t *)(out + o + 2) = (uint16_t)ty;
            *(uint32_t *)(out + o + 4) = (uint32_t)elen;
            o += 8;
            memcpy(out + o, enc_buf, elen);
            o += elen;
        }
    }
    *(uint32_t *)out = dirty;
    if (out_dirty) *out_dirty = dirty;
    if (use_heap) { free(tile_buf); free(enc_buf); }
    return (uint64_t)o;
}

uint64_t qneo_fast_tile_delta_decode(const uint8_t *prev, uint8_t *out_frame, uint32_t w, uint32_t h, uint32_t tile, const uint8_t *pkt, size_t pkt_len) {
    size_t frame_sz = (size_t)w * h;
    memcpy(out_frame, prev, frame_sz);
    if (pkt_len < 4) return frame_sz;
    uint32_t dirty = *(const uint32_t *)pkt;
    size_t o = 4;

    uint8_t stack_tile[256];
    int use_heap = (tile > 16);
    uint8_t *tile_buf = use_heap ? (uint8_t *)malloc((size_t)tile * tile) : stack_tile;
    if (!tile_buf) return 0;

    for (uint32_t i = 0; i < dirty; i++) {
        if (o + 8 > pkt_len) break;
        uint32_t tx = *(const uint16_t *)(pkt + o);
        uint32_t ty = *(const uint16_t *)(pkt + o + 2);
        uint32_t elen = *(const uint32_t *)(pkt + o + 4);
        o += 8;
        if (o + elen > pkt_len) break;
        uint32_t x0 = tx * tile;
        uint32_t y0 = ty * tile;
        uint32_t tw = (x0 + tile <= w) ? tile : (w - x0);
        uint32_t th = (y0 + tile <= h) ? tile : (h - y0);
        size_t tlen = (size_t)tw * th;
        qneo_fast_rle_decode(pkt + o, elen, tile_buf, tlen);
        o += elen;
        size_t idx = 0;
        for (uint32_t r = 0; r < th; r++) {
            size_t off = (size_t)(y0 + r) * w + x0;
            uint8_t left = 0;
            for (uint32_t c = 0; c < tw; c++) {
                uint8_t v = (uint8_t)(left + tile_buf[idx++]);
                out_frame[off + c] = v;
                left = v;
            }
        }
    }
    if (use_heap) free(tile_buf);
    return (uint64_t)frame_sz;
}

int32_t qneo_fast_capture_bgra(uint8_t *out_bgra, uint32_t w, uint32_t h) {
    HDC hs = GetDC(NULL);
    if (!hs) return 0;
    HDC hm = CreateCompatibleDC(hs);
    HBITMAP hb = CreateCompatibleBitmap(hs, (int)w, (int)h);
    if (!hm || !hb) {
        if (hb) DeleteObject(hb);
        if (hm) DeleteDC(hm);
        ReleaseDC(NULL, hs);
        return 0;
    }
    HGDIOBJ old = SelectObject(hm, hb);
    BitBlt(hm, 0, 0, (int)w, (int)h, hs, 0, 0, SRCCOPY);
    SelectObject(hm, old);

    BITMAPINFOHEADER bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.biSize = sizeof(BITMAPINFOHEADER);
    bi.biWidth = (int)w;
    bi.biHeight = -(int)h;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;
    int got = GetDIBits(hm, hb, 0, h, out_bgra, (BITMAPINFO *)&bi, DIB_RGB_COLORS);
    DeleteObject(hb);
    DeleteDC(hm);
    ReleaseDC(NULL, hs);
    return got > 0 ? 1 : 0;
}

int32_t qneo_fast_write_file(const uint8_t *path, size_t path_len, const uint8_t *data, size_t data_len) {
    char pbuf[MAX_PATH];
    if (!path || path_len == 0 || path_len >= MAX_PATH) return 0;
    memcpy(pbuf, path, path_len);
    pbuf[path_len] = '\0';
    FILE *f = fopen(pbuf, "wb");
    if (!f) return 0;
    size_t wr = fwrite(data, 1, data_len, f);
    fclose(f);
    return (wr == data_len) ? 1 : 0;
}

int32_t qneo_fast_bench_real(void) {
    uint32_t w = qneo_fast_screen_w();
    uint32_t h = qneo_fast_screen_h();
    size_t bgra_sz = (size_t)w * h * 4;
    size_t y_sz = (size_t)w * h;
    size_t i420_sz = y_sz + (y_sz / 2);

    uint8_t *bgra = (uint8_t *)malloc(bgra_sz);
    uint8_t *bgra_rec = (uint8_t *)malloc(bgra_sz);
    uint8_t *i420 = (uint8_t *)malloc(i420_sz);
    uint8_t *y_prev = (uint8_t *)malloc(y_sz);
    uint8_t *y_curr = (uint8_t *)malloc(y_sz);
    uint8_t *y_dec = (uint8_t *)malloc(y_sz);
    uint8_t *pkt = (uint8_t *)malloc(y_sz * 2 + 65536);

    if (!bgra || !bgra_rec || !i420 || !y_prev || !y_curr || !y_dec || !pkt) {
        free(bgra); free(bgra_rec); free(i420); free(y_prev); free(y_curr); free(y_dec); free(pkt);
        return 0;
    }

    int cap_ok = qneo_fast_capture_bgra(bgra, w, h);
    if (!cap_ok) {
        for (size_t i = 0; i < bgra_sz; i += 4) {
            bgra[i] = (uint8_t)(i & 255);
            bgra[i + 1] = (uint8_t)((i >> 8) & 255);
            bgra[i + 2] = 120;
            bgra[i + 3] = 255;
        }
    }

    uint64_t t0 = qneo_qpc_now_ns();
    qneo_fast_bgra_to_i420(bgra, w, h, i420, i420_sz);
    uint64_t t1 = qneo_qpc_now_ns();
    qneo_fast_i420_to_bgra(i420, w, h, bgra_rec, bgra_sz);
    uint64_t t2 = qneo_qpc_now_ns();
    uint32_t psnr = qneo_fast_psnr_x100(bgra, bgra_rec, bgra_sz);

    memcpy(y_prev, i420, y_sz);
    memcpy(y_curr, i420, y_sz);

    uint32_t dirty_skip = 0;
    uint64_t ts0 = qneo_qpc_now_ns();
    uint64_t skip_sz = qneo_fast_tile_delta_encode(y_prev, y_curr, w, h, 16, pkt, y_sz * 2 + 65536, &dirty_skip);
    uint64_t ts1 = qneo_qpc_now_ns();

    for (uint32_t y = 200; y < 440 && y < h; y++) {
        for (uint32_t x = 300; x < 780 && x < w; x++) {
            y_curr[(size_t)y * w + x] = (uint8_t)((x + y) & 255);
        }
    }
    uint32_t dirty_hud = 0;
    uint64_t th0 = qneo_qpc_now_ns();
    uint64_t hud_sz = qneo_fast_tile_delta_encode(y_prev, y_curr, w, h, 16, pkt, y_sz * 2 + 65536, &dirty_hud);
    uint64_t th1 = qneo_qpc_now_ns();
    qneo_fast_tile_delta_decode(y_prev, y_dec, w, h, 16, pkt, (size_t)hud_sz);
    uint64_t hud_errs = qneo_fast_diff_count(y_curr, y_sz, y_dec, y_sz);

    uint64_t full_sz = qneo_fast_rle_encode(i420, i420_sz, pkt, y_sz * 2 + 65536);
    uint8_t fhdr[24] = {0};
    fhdr[0] = 'Q'; fhdr[1] = 'N'; fhdr[2] = 'E'; fhdr[3] = 'F';
    *(uint32_t *)(fhdr + 4) = 2;
    *(uint32_t *)(fhdr + 8) = w;
    *(uint32_t *)(fhdr + 12) = h;
    *(uint32_t *)(fhdr + 16) = 60;
    *(uint32_t *)(fhdr + 20) = 2;
    FILE *qf = fopen("real_capture_test.qneo", "wb");
    if (qf) {
        fwrite(fhdr, 1, sizeof(fhdr), qf);
        uint32_t psz = (uint32_t)hud_sz;
        fwrite(&psz, 1, 4, qf);
        fwrite(pkt, 1, (size_t)hud_sz, qf);
        fclose(qf);
    }

    double i420_ms = (double)(t1 - t0) / 1e6;
    double rec_ms = (double)(t2 - t1) / 1e6;
    double skip_ms = (double)(ts1 - ts0) / 1e6;
    double hud_ms = (double)(th1 - th0) / 1e6;
    double hud_fps = (hud_ms > 0.01) ? (1000.0 / hud_ms) : 9999.0;
    double skip_fps = (skip_ms > 0.01) ? (1000.0 / skip_ms) : 9999.0;
    double ratio_key = (full_sz > 0) ? ((double)bgra_sz / (double)full_sz) : 0.0;
    double ratio_hud = (hud_sz > 0) ? ((double)y_sz / (double)hud_sz) : 0.0;

    printf("QNEOqwyenxen v2.0.0 REAL %ux%u BENCH (capture=%s)\n", w, h, cap_ok ? "LIVE_SCREEN" : "SYNTH");
    printf("  BGRA->I420:   %.2f ms (%.2f MB -> %.2f MB)\n", i420_ms, bgra_sz / 1048576.0, i420_sz / 1048576.0);
    printf("  I420->BGRA:   %.2f ms | Roundtrip PSNR: %.2f dB\n", rec_ms, psnr / 100.0);
    printf("  KeyFrame:     %llu B (%.2fx vs BGRA)\n", (unsigned long long)full_sz, ratio_key);
    printf("  Static Skip:  %llu B (dirty=%u tiles) in %.2f ms (~%.0f FPS)\n", (unsigned long long)skip_sz, dirty_skip, skip_ms, skip_fps);
    printf("  15%% HUD Delta:%llu B (dirty=%u tiles, %.1fx) in %.2f ms (~%.0f FPS) | errors=%llu\n",
        (unsigned long long)hud_sz, dirty_hud, ratio_hud, hud_ms, hud_fps, (unsigned long long)hud_errs);

    int ok = (hud_errs == 0 && dirty_skip == 0 && hud_sz > 0);
    free(bgra); free(bgra_rec); free(i420); free(y_prev); free(y_curr); free(y_dec); free(pkt);
    return ok ? 1 : 0;
}
