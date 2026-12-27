#ifndef LIFESCREEN_SCREENSHOT_ENGINE_H
#define LIFESCREEN_SCREENSHOT_ENGINE_H

#include <stdint.h>
#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float brightness;
    float contrast;
    float saturation;
    float sharpness;
    float vignette;
    int color_preset;
} ScreenshotFilterConfig;

void screenshot_engine_shutdown(void);
bool screenshot_capture_fullscreen(void);
bool screenshot_capture_region_interactive(HWND owner);
bool screenshot_has_image(void);
int screenshot_get_width(void);
int screenshot_get_height(void);

void screenshot_set_filters(const ScreenshotFilterConfig* cfg);
void screenshot_mark_dirty(void);

void screenshot_begin_stroke(int tool, float x0, float y0, uint32_t rgba_color, float thickness);
void screenshot_update_stroke(float x1, float y1);
void screenshot_end_stroke(void);
void screenshot_undo_annotation(void);
void screenshot_clear_annotations(void);
int screenshot_get_annotation_count(void);

bool screenshot_get_dx11_preview(void* d3d_device, void* d3d_context, void** out_srv, int* out_w, int* out_h);
bool screenshot_save_png(const char* output_dir_utf8, char* out_path_utf8, int max_path);
bool screenshot_copy_to_clipboard(HWND owner);

#ifdef __cplusplus
}
#endif

#endif
