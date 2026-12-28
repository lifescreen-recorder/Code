#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <windows.h>

extern uint64_t qneo_qpc_now_ns(void);
extern uint32_t qneo_fast_screen_w(void);
extern uint32_t qneo_fast_screen_h(void);
extern uint64_t qneo_fast_diff_count(const uint8_t *prev, size_t prev_len, const uint8_t *curr, size_t curr_len);
extern uint64_t qneo_fast_bgra_to_i420(const uint8_t *bgra, uint32_t w, uint32_t h, uint8_t *out_i420, size_t out_cap);
extern uint64_t qneo_fast_rle_encode(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap);
extern uint64_t qneo_fast_rle_decode(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap);
extern uint64_t qneo_fast_tile_delta_encode(const uint8_t *prev, const uint8_t *curr, uint32_t w, uint32_t h, uint32_t tile, uint8_t *out, size_t out_cap, uint32_t *out_dirty);
extern uint64_t qneo_fast_tile_delta_decode(const uint8_t *prev, uint8_t *out_frame, uint32_t w, uint32_t h, uint32_t tile, const uint8_t *pkt, size_t pkt_len);
extern int32_t qneo_fast_capture_bgra(uint8_t *out_bgra, uint32_t w, uint32_t h);

static int find_ffmpeg(char *out, size_t cap) {
    if (GetFileAttributesA("D:\\Programms\\ffmpeg\\bin\\ffmpeg.exe") != INVALID_FILE_ATTRIBUTES) {
        strncpy(out, "D:\\Programms\\ffmpeg\\bin\\ffmpeg.exe", cap - 1);
        out[cap - 1] = '\0';
        return 1;
    }
    DWORD n = SearchPathA(NULL, "ffmpeg.exe", NULL, (DWORD)cap, out, NULL);
    return (n > 0 && n < cap) ? 1 : 0;
}

int32_t qneo_record_and_transcode(const uint8_t *qneo_path_ptr, size_t qneo_path_len, const uint8_t *mp4_path_ptr, size_t mp4_path_len, uint32_t frame_count, uint32_t fps) {
    if (!qneo_path_ptr || qneo_path_len == 0 || qneo_path_len >= MAX_PATH) return 0;
    if (!mp4_path_ptr || mp4_path_len == 0 || mp4_path_len >= MAX_PATH) return 0;
    char qpath[MAX_PATH], mpath[MAX_PATH];
    memcpy(qpath, qneo_path_ptr, qneo_path_len); qpath[qneo_path_len] = '\0';
    memcpy(mpath, mp4_path_ptr, mp4_path_len); mpath[mp4_path_len] = '\0';

    if (frame_count < 2) frame_count = 30;
    if (fps < 5) fps = 30;

    uint32_t w = (qneo_fast_screen_w() + 1u) & ~1u;
    uint32_t h = (qneo_fast_screen_h() + 1u) & ~1u;
    size_t bgra_sz = (size_t)w * h * 4;
    size_t y_sz = (size_t)w * h;
    size_t i420_sz = y_sz + y_sz / 2;
    size_t pkt_cap = i420_sz * 2 + 65536;

    uint8_t *bgra = (uint8_t *)malloc(bgra_sz);
    uint8_t *i420 = (uint8_t *)malloc(i420_sz);
    uint8_t *prev_y = (uint8_t *)malloc(y_sz);
    uint8_t *prev_u = (uint8_t *)malloc(y_sz / 4);
    uint8_t *prev_v = (uint8_t *)malloc(y_sz / 4);
    uint8_t *pkt = (uint8_t *)malloc(pkt_cap);
    if (!bgra || !i420 || !prev_y || !prev_u || !prev_v || !pkt) {
        free(bgra); free(i420); free(prev_y); free(prev_u); free(prev_v); free(pkt);
        return 0;
    }

    FILE *qf = fopen(qpath, "wb");
    if (!qf) {
        free(bgra); free(i420); free(prev_y); free(prev_u); free(prev_v); free(pkt);
        return 0;
    }

    uint8_t fhdr[24] = {0};
    fhdr[0] = 'Q'; fhdr[1] = 'N'; fhdr[2] = 'E'; fhdr[3] = 'F';
    *(uint32_t *)(fhdr + 4) = 2;
    *(uint32_t *)(fhdr + 8) = w;
    *(uint32_t *)(fhdr + 12) = h;
    *(uint32_t *)(fhdr + 16) = fps;
    *(uint32_t *)(fhdr + 20) = frame_count;
    fwrite(fhdr, 1, sizeof(fhdr), qf);

    uint64_t total_qneo_bytes = sizeof(fhdr);
    uint32_t interval_ms = 1000u / fps;
    uint32_t skip_frames = 0;

    uint64_t t_start = qneo_qpc_now_ns();
    for (uint32_t f = 0; f < frame_count; f++) {
        qneo_fast_capture_bgra(bgra, w, h);
        qneo_fast_bgra_to_i420(bgra, w, h, i420, i420_sz);
        if (f == 0) {
            uint64_t plen = qneo_fast_rle_encode(i420, i420_sz, pkt, pkt_cap);
            uint8_t ftype = 1;
            uint32_t sz32 = (uint32_t)plen;
            fwrite(&ftype, 1, 1, qf);
            fwrite(&sz32, 1, 4, qf);
            fwrite(pkt, 1, (size_t)plen, qf);
            total_qneo_bytes += 5 + plen;
            memcpy(prev_y, i420, y_sz);
            memcpy(prev_u, i420 + y_sz, y_sz / 4);
            memcpy(prev_v, i420 + y_sz + y_sz / 4, y_sz / 4);
        } else {
            uint32_t dirty = 0;
            uint64_t plen = qneo_fast_tile_delta_encode(prev_y, i420, w, h, 16, pkt, pkt_cap, &dirty);
            if (dirty == 0) {
                skip_frames++;
                uint8_t ftype = 3;
                uint32_t sz32 = 0;
                fwrite(&ftype, 1, 1, qf);
                fwrite(&sz32, 1, 4, qf);
                total_qneo_bytes += 5;
            } else {
                uint8_t ftype = 2;
                uint32_t sz32 = (uint32_t)plen;
                fwrite(&ftype, 1, 1, qf);
                fwrite(&sz32, 1, 4, qf);
                fwrite(pkt, 1, (size_t)plen, qf);
                total_qneo_bytes += 5 + plen;
                memcpy(prev_y, i420, y_sz);
            }
        }
        if (interval_ms > 1) Sleep(interval_ms);
    }
    fclose(qf);
    double rec_s = (double)(qneo_qpc_now_ns() - t_start) / 1e9;

    char ff[MAX_PATH];
    int transcoded = 0;
    if (find_ffmpeg(ff, MAX_PATH)) {
        FILE *in = fopen(qpath, "rb");
        if (in) {
            uint8_t rhdr[24];
            if (fread(rhdr, 1, 24, in) == 24 && memcmp(rhdr, "QNEF", 4) == 0) {
                uint32_t rw = *(uint32_t *)(rhdr + 8);
                uint32_t rh = *(uint32_t *)(rhdr + 12);
                uint32_t rfps = *(uint32_t *)(rhdr + 16);
                uint32_t rcnt = *(uint32_t *)(rhdr + 20);
                char cmd[1024];
                snprintf(cmd, sizeof(cmd),
                    "\"\"%s\" -y -loglevel error -f rawvideo -pix_fmt yuv420p -s %ux%u -r %u -i - -c:v libx264 -preset fast -crf 20 -movflags +faststart \"%s\"\"",
                    ff, rw, rh, rfps, mpath);
                FILE *pipe = _popen(cmd, "wb");
                if (pipe) {
                    size_t ry_sz = (size_t)rw * rh;
                    size_t ri420_sz = ry_sz + ry_sz / 2;
                    uint8_t *dec_y = (uint8_t *)malloc(ry_sz);
                    uint8_t *cur_i420 = (uint8_t *)malloc(ri420_sz);
                    if (dec_y && cur_i420) {
                        for (uint32_t f = 0; f < rcnt; f++) {
                            uint8_t ftype = 0;
                            uint32_t sz32 = 0;
                            if (fread(&ftype, 1, 1, in) != 1 || fread(&sz32, 1, 4, in) != 4) break;
                            if (sz32 > 0 && sz32 <= pkt_cap) {
                                if (fread(pkt, 1, sz32, in) != sz32) break;
                            }
                            if (ftype == 1) {
                                qneo_fast_rle_decode(pkt, sz32, cur_i420, ri420_sz);
                                memcpy(prev_y, cur_i420, ry_sz);
                            } else if (ftype == 2) {
                                qneo_fast_tile_delta_decode(prev_y, dec_y, rw, rh, 16, pkt, sz32);
                                memcpy(prev_y, dec_y, ry_sz);
                                memcpy(cur_i420, dec_y, ry_sz);
                            } else if (ftype == 3) {
                                memcpy(cur_i420, prev_y, ry_sz);
                            }
                            fwrite(cur_i420, 1, ri420_sz, pipe);
                        }
                    }
                    free(dec_y);
                    free(cur_i420);
                    int rc = _pclose(pipe);
                    transcoded = (rc == 0) ? 1 : 0;
                }
            }
            fclose(in);
        }
    }

    printf("QNEOqwyenxen Record->MP4: frames=%u (skips=%u), qneo=%llu B in %.2fs, mp4_ok=%d\n",
        frame_count, skip_frames, (unsigned long long)total_qneo_bytes, rec_s, transcoded);

    free(bgra); free(i420); free(prev_y); free(prev_u); free(prev_v); free(pkt);
    return transcoded ? 1 : 0;
}
