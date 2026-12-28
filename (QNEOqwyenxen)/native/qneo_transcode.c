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

int32_t qneo_transcode_file_to_mp4_ex(const char *qpath, const char *wav_path, const char *mpath) {
    char ff[MAX_PATH];
    if (!find_ffmpeg(ff, MAX_PATH)) return 0;
    FILE *in = fopen(qpath, "rb");
    if (!in) return 0;

    uint8_t rhdr[24];
    if (fread(rhdr, 1, 24, in) != 24 || memcmp(rhdr, "QNEF", 4) != 0) {
        fclose(in);
        return 0;
    }
    uint32_t rw = *(uint32_t *)(rhdr + 8);
    uint32_t rh = *(uint32_t *)(rhdr + 12);
    uint32_t rfps = *(uint32_t *)(rhdr + 16);
    uint32_t rcnt = *(uint32_t *)(rhdr + 20);
    if (rw == 0 || rh == 0 || rcnt == 0 || (rw & 1u) || (rh & 1u)) {
        fclose(in);
        return 0;
    }
    if (rfps == 0) rfps = 30;
    double fps_val = (double)rfps;
    if (rfps >= 1000) {
        fps_val = (double)rfps / 1000.0;
    }
    if (fps_val < 1.0) fps_val = 1.0;

    int has_wav = 0;
    if (wav_path && wav_path[0] != '\0') {
        DWORD attr = GetFileAttributesA(wav_path);
        if (attr != INVALID_FILE_ATTRIBUTES) {
            WIN32_FILE_ATTRIBUTE_DATA fad;
            if (GetFileAttributesExA(wav_path, GetFileExInfoStandard, &fad) && fad.nFileSizeLow > 44) {
                has_wav = 1;
            }
        }
    }

    size_t y_sz = (size_t)rw * rh;
    size_t uv_sz = y_sz / 4;
    size_t i420_sz = y_sz + uv_sz * 2;
    size_t pkt_cap = i420_sz * 2 + 65536;

    uint8_t *prev_y = (uint8_t *)malloc(y_sz);
    uint8_t *prev_u = (uint8_t *)malloc(uv_sz);
    uint8_t *prev_v = (uint8_t *)malloc(uv_sz);
    uint8_t *dec_y = (uint8_t *)malloc(y_sz);
    uint8_t *dec_u = (uint8_t *)malloc(uv_sz);
    uint8_t *dec_v = (uint8_t *)malloc(uv_sz);
    uint8_t *cur_i420 = (uint8_t *)malloc(i420_sz);
    uint8_t *pkt = (uint8_t *)malloc(pkt_cap);
    if (!prev_y || !prev_u || !prev_v || !dec_y || !dec_u || !dec_v || !cur_i420 || !pkt) {
        free(prev_y); free(prev_u); free(prev_v);
        free(dec_y); free(dec_u); free(dec_v);
        free(cur_i420); free(pkt);
        fclose(in);
        return 0;
    }

    char cmd[1536];
    if (has_wav) {
        snprintf(cmd, sizeof(cmd),
            "\"\"%s\" -y -loglevel error -f rawvideo -pix_fmt yuv420p -s %ux%u -r %.3f -i - -i \"%s\" -c:v libx264 -preset fast -crf 20 -pix_fmt yuv420p -r 30 -c:a aac -b:a 192k -shortest -movflags +faststart \"%s\"\"",
            ff, rw, rh, fps_val, wav_path, mpath);
    } else {
        snprintf(cmd, sizeof(cmd),
            "\"\"%s\" -y -loglevel error -f rawvideo -pix_fmt yuv420p -s %ux%u -r %.3f -i - -c:v libx264 -preset fast -crf 20 -pix_fmt yuv420p -r 30 -movflags +faststart \"%s\"\"",
            ff, rw, rh, fps_val, mpath);
    }
    FILE *pipe = _popen(cmd, "wb");
    if (!pipe) {
        free(prev_y); free(prev_u); free(prev_v);
        free(dec_y); free(dec_u); free(dec_v);
        free(cur_i420); free(pkt);
        fclose(in);
        return 0;
    }

    for (uint32_t f = 0; f < rcnt; f++) {
        uint8_t ftype = 0;
        if (fread(&ftype, 1, 1, in) != 1) break;
        if (ftype == 1) {
            uint32_t sz32 = 0;
            if (fread(&sz32, 1, 4, in) != 4 || sz32 > pkt_cap) break;
            if (fread(pkt, 1, sz32, in) != sz32) break;
            qneo_fast_rle_decode(pkt, sz32, cur_i420, i420_sz);
            memcpy(prev_y, cur_i420, y_sz);
            memcpy(prev_u, cur_i420 + y_sz, uv_sz);
            memcpy(prev_v, cur_i420 + y_sz + uv_sz, uv_sz);
        } else if (ftype == 2) {
            uint32_t lens[3] = {0, 0, 0};
            if (fread(lens, 4, 3, in) != 3) break;
            if (lens[0] > pkt_cap || lens[1] > pkt_cap || lens[2] > pkt_cap) break;
            if (lens[0] > 0) {
                if (fread(pkt, 1, lens[0], in) != lens[0]) break;
                qneo_fast_tile_delta_decode(prev_y, dec_y, rw, rh, 16, pkt, lens[0]);
                memcpy(prev_y, dec_y, y_sz);
            }
            if (lens[1] > 0) {
                if (fread(pkt, 1, lens[1], in) != lens[1]) break;
                qneo_fast_tile_delta_decode(prev_u, dec_u, rw / 2, rh / 2, 8, pkt, lens[1]);
                memcpy(prev_u, dec_u, uv_sz);
            }
            if (lens[2] > 0) {
                if (fread(pkt, 1, lens[2], in) != lens[2]) break;
                qneo_fast_tile_delta_decode(prev_v, dec_v, rw / 2, rh / 2, 8, pkt, lens[2]);
                memcpy(prev_v, dec_v, uv_sz);
            }
            memcpy(cur_i420, prev_y, y_sz);
            memcpy(cur_i420 + y_sz, prev_u, uv_sz);
            memcpy(cur_i420 + y_sz + uv_sz, prev_v, uv_sz);
        } else if (ftype == 3) {
            uint32_t sz32 = 0;
            if (fread(&sz32, 1, 4, in) != 4) break;
            memcpy(cur_i420, prev_y, y_sz);
            memcpy(cur_i420 + y_sz, prev_u, uv_sz);
            memcpy(cur_i420 + y_sz + uv_sz, prev_v, uv_sz);
        } else {
            break;
        }
        fwrite(cur_i420, 1, i420_sz, pipe);
    }

    int rc = _pclose(pipe);
    fclose(in);
    free(prev_y); free(prev_u); free(prev_v);
    free(dec_y); free(dec_u); free(dec_v);
    free(cur_i420); free(pkt);
    return (rc == 0) ? 1 : 0;
}

int32_t qneo_transcode_file_to_mp4(const char *qpath, const char *mpath) {
    return qneo_transcode_file_to_mp4_ex(qpath, NULL, mpath);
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
    size_t uv_sz = y_sz / 4;
    size_t i420_sz = y_sz + uv_sz * 2;
    size_t pkt_cap = i420_sz * 2 + 65536;

    uint8_t *bgra = (uint8_t *)malloc(bgra_sz);
    uint8_t *i420 = (uint8_t *)malloc(i420_sz);
    uint8_t *prev_y = (uint8_t *)malloc(y_sz);
    uint8_t *prev_u = (uint8_t *)malloc(uv_sz);
    uint8_t *prev_v = (uint8_t *)malloc(uv_sz);
    uint8_t *pkt_y = (uint8_t *)malloc(pkt_cap);
    uint8_t *pkt_u = (uint8_t *)malloc(uv_sz * 2 + 16384);
    uint8_t *pkt_v = (uint8_t *)malloc(uv_sz * 2 + 16384);
    if (!bgra || !i420 || !prev_y || !prev_u || !prev_v || !pkt_y || !pkt_u || !pkt_v) {
        free(bgra); free(i420); free(prev_y); free(prev_u); free(prev_v);
        free(pkt_y); free(pkt_u); free(pkt_v);
        return 0;
    }

    FILE *qf = fopen(qpath, "wb");
    if (!qf) {
        free(bgra); free(i420); free(prev_y); free(prev_u); free(prev_v);
        free(pkt_y); free(pkt_u); free(pkt_v);
        return 0;
    }

    uint8_t fhdr[24] = {0};
    fhdr[0] = 'Q'; fhdr[1] = 'N'; fhdr[2] = 'E'; fhdr[3] = 'F';
    *(uint32_t *)(fhdr + 4) = 3;
    *(uint32_t *)(fhdr + 8) = w;
    *(uint32_t *)(fhdr + 12) = h;
    *(uint32_t *)(fhdr + 16) = fps * 1000u;
    *(uint32_t *)(fhdr + 20) = frame_count;
    fwrite(fhdr, 1, sizeof(fhdr), qf);

    uint64_t total_qneo_bytes = sizeof(fhdr);
    uint32_t interval_ms = 1000u / fps;
    uint32_t skip_frames = 0;

    uint64_t t_start = qneo_qpc_now_ns();
    for (uint32_t f = 0; f < frame_count; f++) {
        qneo_fast_capture_bgra(bgra, w, h);
        qneo_fast_bgra_to_i420(bgra, w, h, i420, i420_sz);
        const uint8_t *cur_y = i420;
        const uint8_t *cur_u = i420 + y_sz;
        const uint8_t *cur_v = i420 + y_sz + uv_sz;
        if (f == 0) {
            uint64_t plen = qneo_fast_rle_encode(i420, i420_sz, pkt_y, pkt_cap);
            uint8_t ftype = 1;
            uint32_t sz32 = (uint32_t)plen;
            fwrite(&ftype, 1, 1, qf);
            fwrite(&sz32, 1, 4, qf);
            fwrite(pkt_y, 1, (size_t)plen, qf);
            total_qneo_bytes += 5 + plen;
            memcpy(prev_y, cur_y, y_sz);
            memcpy(prev_u, cur_u, uv_sz);
            memcpy(prev_v, cur_v, uv_sz);
        } else {
            uint32_t dy = 0, du = 0, dv = 0;
            uint64_t ly = qneo_fast_tile_delta_encode(prev_y, cur_y, w, h, 16, pkt_y, pkt_cap, &dy);
            uint64_t lu = qneo_fast_tile_delta_encode(prev_u, cur_u, w / 2, h / 2, 8, pkt_u, uv_sz * 2 + 16384, &du);
            uint64_t lv = qneo_fast_tile_delta_encode(prev_v, cur_v, w / 2, h / 2, 8, pkt_v, uv_sz * 2 + 16384, &dv);
            if (dy == 0 && du == 0 && dv == 0) {
                skip_frames++;
                uint8_t ftype = 3;
                uint32_t sz32 = 0;
                fwrite(&ftype, 1, 1, qf);
                fwrite(&sz32, 1, 4, qf);
                total_qneo_bytes += 5;
            } else {
                uint8_t ftype = 2;
                uint32_t lens[3] = { (uint32_t)ly, (uint32_t)lu, (uint32_t)lv };
                fwrite(&ftype, 1, 1, qf);
                fwrite(lens, 4, 3, qf);
                if (ly > 0) fwrite(pkt_y, 1, (size_t)ly, qf);
                if (lu > 0) fwrite(pkt_u, 1, (size_t)lu, qf);
                if (lv > 0) fwrite(pkt_v, 1, (size_t)lv, qf);
                total_qneo_bytes += 13 + ly + lu + lv;
                memcpy(prev_y, cur_y, y_sz);
                memcpy(prev_u, cur_u, uv_sz);
                memcpy(prev_v, cur_v, uv_sz);
            }
        }
        if (interval_ms > 1) Sleep(interval_ms);
    }
    double rec_s = (double)(qneo_qpc_now_ns() - t_start) / 1e9;
    uint32_t fps_milli = (rec_s > 0.05) ? (uint32_t)(((double)frame_count / rec_s) * 1000.0) : (fps * 1000u);
    if (fps_milli < 1000u) fps_milli = 1000u;
    fseek(qf, 16, SEEK_SET);
    fwrite(&fps_milli, 1, 4, qf);
    fclose(qf);

    int transcoded = qneo_transcode_file_to_mp4_ex(qpath, NULL, mpath);
    printf("QNEOqwyenxen COLOR Record->MP4: frames=%u (skips=%u), actual_fps=%.2f, qneo=%llu B in %.2fs, mp4_ok=%d\n",
        frame_count, skip_frames, (double)fps_milli / 1000.0, (unsigned long long)total_qneo_bytes, rec_s, transcoded);

    free(bgra); free(i420); free(prev_y); free(prev_u); free(prev_v);
    free(pkt_y); free(pkt_u); free(pkt_v);
    return transcoded ? 1 : 0;
}
