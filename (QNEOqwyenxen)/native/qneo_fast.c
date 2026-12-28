#include <stdint.h>
#include <stddef.h>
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
            for (size_t k = 0; k < lit; k++) out[o++] = in[i + k];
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
            for (size_t k = 0; k < count; k++) out[o++] = val;
        } else {
            size_t count = (size_t)hdr + 1;
            if (o + count > out_cap) count = out_cap - o;
            if (i + count > in_len) count = in_len - i;
            for (size_t k = 0; k < count; k++) out[o++] = in[i++];
        }
    }
    return (uint64_t)o;
}
