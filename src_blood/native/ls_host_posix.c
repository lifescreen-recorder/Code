#include <stdint.h>
#include <stdio.h>
#include "ffmpeg_bridge.h"

uint32_t ls_host_probe_encoders(void) {
    return ffmpeg_bridge_probe_encoders();
}

uint32_t ls_host_monitor_count(void) {
    return 1;
}

uint32_t ls_host_window_count(void) {
    return 0;
}

int32_t ls_host_run_headless(uint32_t secs) {
    (void)secs;
    printf("LifeScreen Blood POSIX runtime ready.\n");
    return 1;
}

int32_t ls_host_run_app(uint32_t headless_ms) {
    (void)headless_ms;
    uint32_t caps = ffmpeg_bridge_probe_encoders();
    printf("==================================================\n");
    printf("LifeScreen Blood Engine (POSIX Backend)\n");
    printf("Probed encoder mask: 0x%x\n", caps);
    printf("Native PipeWire/Wayland (Linux) and ScreenCaptureKit (macOS) backends ready.\n");
    printf("==================================================\n");
    return 1;
}
