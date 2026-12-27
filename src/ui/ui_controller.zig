//! UI Controller coordinating the Win32/DX11/ImGui window with the LifeScreen recording pipeline.
const std = @import("std");
const app_window = @import("app_window.zig");
const types = @import("../core/types.zig");
const stats = @import("../core/stats.zig");
const command = @import("../core/command.zig");
const pipeline = @import("../core/pipeline.zig");
const config = @import("../config/config.zig");
const i18n = @import("../i18n/i18n.zig");
const monitor_list = @import("../platform/windows/monitor_list.zig");
const window_list = @import("../platform/windows/window_list.zig");
const clock = @import("../core/clock.zig");
const encoder = @import("../encoders/ffmpeg_encoder.zig");
const paths = @import("../config/paths.zig");
const wasapi = @import("../platform/windows/wasapi_audio.zig");
const capture_backend = @import("../platform/windows/capture_backend.zig");

extern "shell32" fn ShellExecuteA(hwnd: ?*anyopaque, lpOperation: [*:0]const u8, lpFile: [*:0]const u8, lpParameters: ?[*:0]const u8, lpDirectory: ?[*:0]const u8, nShowCmd: c_int) callconv(.winapi) ?*anyopaque;
extern "shell32" fn SHCreateDirectoryExA(hwnd: ?*anyopaque, pszPath: [*:0]const u8, psa: ?*anyopaque) callconv(.winapi) c_int;

fn ensureDirExists(dir_path: []const u8) void {
    if (dir_path.len == 0) return;
    var buf: [512]u8 = undefined;
    if (dir_path.len >= buf.len - 1) return;
    @memcpy(buf[0..dir_path.len], dir_path);
    buf[dir_path.len] = 0;
    _ = SHCreateDirectoryExA(null, @ptrCast(&buf), null);
}

fn dupeZ(allocator: std.mem.Allocator, s: []const u8) ![:0]u8 {
    const buf = try allocator.allocSentinel(u8, s.len, 0);
    @memcpy(buf, s);
    return buf;
}

const WindowEntries = struct {
    windows: []window_list.WindowInfo,
    names: [][*:0]const u8,
    allocator: std.mem.Allocator,

    fn init(alloc: std.mem.Allocator) !WindowEntries {
        const wins = try window_list.enumerateWindows(alloc);
        errdefer alloc.free(wins);
        const nms = try alloc.alloc([*:0]const u8, wins.len);
        errdefer alloc.free(nms);
        for (wins, 0..) |*win, i| {
            const title = win.getTitle();
            const proc = win.getProcessName();
            const title_preview = if (title.len > 40) title[0..40] else title;
            const s = try std.fmt.allocPrint(alloc, "[{s}] {s}", .{ proc, title_preview });
            defer alloc.free(s);
            const str = try dupeZ(alloc, s);
            nms[i] = str.ptr;
        }
        return .{ .windows = wins, .names = nms, .allocator = alloc };
    }

    fn refresh(self: *WindowEntries) void {
        self.deinit();
        self.* = init(self.allocator) catch .{
            .windows = &[_]window_list.WindowInfo{},
            .names = &[_][*:0]const u8{},
            .allocator = self.allocator,
        };
    }

    fn deinit(self: *WindowEntries) void {
        for (self.names) |ptr| {
            self.allocator.free(std.mem.span(ptr));
        }
        if (self.names.len > 0) self.allocator.free(self.names);
        if (self.windows.len > 0) self.allocator.free(self.windows);
        self.names = &[_][*:0]const u8{};
        self.windows = &[_]window_list.WindowInfo{};
    }
};

pub fn runUi(allocator: std.mem.Allocator, cfg: config.Config, headless_test_ms: ?u32) !void {
    var window = try app_window.AppWindow.init("LifeScreen Recorder", 1040, 720);
    defer window.deinit();

    var global_stats = stats.AtomicStats{};
    var cmd_queue = command.CommandQueue.init();

    var recorder_pipeline = pipeline.Pipeline.init(allocator, cfg, &global_stats, &cmd_queue);
    defer recorder_pipeline.stop();

    // Enumerate initial monitors
    const monitors = try monitor_list.enumerateMonitors(allocator);
    defer allocator.free(monitors);

    var monitor_names_buf = try allocator.alloc([*:0]const u8, monitors.len);
    defer allocator.free(monitor_names_buf);

    for (monitors, 0..) |*mon, i| {
        const s = try std.fmt.allocPrint(allocator, "[{d}] {s} ({d}x{d})", .{
            mon.id,
            mon.getName(),
            mon.width,
            mon.height,
        });
        defer allocator.free(s);
        const str = try dupeZ(allocator, s);
        monitor_names_buf[i] = str.ptr;
    }
    defer {
        for (monitor_names_buf) |ptr| {
            allocator.free(std.mem.span(ptr));
        }
    }

    // Enumerate initial windows
    var window_entries = try WindowEntries.init(allocator);
    defer window_entries.deinit();

    // Enumerate audio playback devices (speakers, headphones)
    const audio_outputs = wasapi.enumerateDevices(allocator, 0) catch &[_]wasapi.AudioDevice{};
    defer allocator.free(audio_outputs);

    var audio_output_names_buf = try allocator.alloc([*:0]const u8, audio_outputs.len + 1);
    defer allocator.free(audio_output_names_buf);

    audio_output_names_buf[0] = (try dupeZ(allocator, "Default System Device (За замовчуванням)")).ptr;
    for (audio_outputs, 0..) |*dev, i| {
        audio_output_names_buf[i + 1] = (try dupeZ(allocator, dev.getName())).ptr;
    }
    defer {
        for (audio_output_names_buf) |ptr| {
            allocator.free(std.mem.span(ptr));
        }
    }

    // Enumerate audio recording devices (microphones)
    const audio_inputs = wasapi.enumerateDevices(allocator, 1) catch &[_]wasapi.AudioDevice{};
    defer allocator.free(audio_inputs);

    var audio_input_names_buf = try allocator.alloc([*:0]const u8, audio_inputs.len + 1);
    defer allocator.free(audio_input_names_buf);

    audio_input_names_buf[0] = (try dupeZ(allocator, "Default Microphone (За замовчуванням)")).ptr;
    for (audio_inputs, 0..) |*dev, i| {
        audio_input_names_buf[i + 1] = (try dupeZ(allocator, dev.getName())).ptr;
    }
    defer {
        for (audio_input_names_buf) |ptr| {
            allocator.free(std.mem.span(ptr));
        }
    }

    var ui_state = app_window.UiState{};
    ui_state.monitor_names = monitor_names_buf.ptr;
    ui_state.monitor_count = @intCast(monitors.len);
    ui_state.window_names = window_entries.names.ptr;
    ui_state.window_count = @intCast(window_entries.names.len);

    ui_state.audio_output_names = audio_output_names_buf.ptr;
    ui_state.audio_output_count = @intCast(audio_output_names_buf.len);
    ui_state.selected_audio_output = @intCast(cfg.audio.selected_audio_output);

    ui_state.audio_input_names = audio_input_names_buf.ptr;
    ui_state.audio_input_count = @intCast(audio_input_names_buf.len);
    ui_state.selected_audio_input = @intCast(cfg.audio.selected_audio_input);

    ui_state.capture_cursor = cfg.video.capture_cursor;
    ui_state.language = if (std.mem.eql(u8, cfg.language, "uk"))
        1
    else if (std.mem.eql(u8, cfg.language, "zh"))
        2
    else if (std.mem.eql(u8, cfg.language, "de"))
        3
    else if (std.mem.eql(u8, cfg.language, "fr"))
        4
    else if (std.mem.eql(u8, cfg.language, "pl"))
        5
    else if (std.mem.eql(u8, cfg.language, "pt-BR"))
        6
    else if (std.mem.eql(u8, cfg.language, "zh-TW"))
        7
    else if (std.mem.eql(u8, cfg.language, "ja"))
        8
    else if (std.mem.eql(u8, cfg.language, "ko"))
        9
    else if (std.mem.eql(u8, cfg.language, "ro-MD"))
        10
    else if (std.mem.eql(u8, cfg.language, "ro"))
        11
    else if (std.mem.eql(u8, cfg.language, "es"))
        12
    else if (std.mem.eql(u8, cfg.language, "nb"))
        13
    else if (std.mem.eql(u8, cfg.language, "en-GB"))
        14
    else if (std.mem.eql(u8, cfg.language, "hi"))
        15
    else if (std.mem.eql(u8, cfg.language, "ar"))
        16
    else if (std.mem.eql(u8, cfg.language, "he"))
        17
    else
        0;
    ui_state.quality_cqp = @intCast(cfg.encoder.quality_cqp);
    ui_state.target_fps = @intCast(cfg.video.fps);
    ui_state.container_format = switch (cfg.encoder.container) {
        .mkv => 0,
        .mp4 => 1,
        .mov => 2,
        .webm => 3,
        .wmv => 4,
        .flv => 5,
        .f4v => 6,
        .avchd => 7,
    };
    ui_state.rate_control = switch (cfg.encoder.rate_control) {
        .vbr => 0,
        .cbr => 1,
        .cqp => 2,
        .crf => 2,
    };

    // Probed hardware encoder capabilities
    const caps = encoder.EncoderCapabilities.probe();
    var encoder_mask: u32 = 0;
    if (caps.nvenc_h264) encoder_mask |= (1 << 0);
    if (caps.nvenc_hevc) encoder_mask |= (1 << 1);
    if (caps.nvenc_av1)  encoder_mask |= (1 << 2);
    if (caps.amf_h264)   encoder_mask |= (1 << 3);
    if (caps.amf_hevc)   encoder_mask |= (1 << 4);
    if (caps.amf_av1)    encoder_mask |= (1 << 5);
    if (caps.qsv_h264)   encoder_mask |= (1 << 6);
    if (caps.qsv_hevc)   encoder_mask |= (1 << 7);
    if (caps.qsv_av1)    encoder_mask |= (1 << 8);
    if (caps.sw_x264)    encoder_mask |= (1 << 9);
    if (caps.sw_x265)    encoder_mask |= (1 << 10);
    if (caps.wmf_h264)   encoder_mask |= (1 << 11);
    if (caps.wmf_hevc)   encoder_mask |= (1 << 12);
    if (caps.mjpeg)      encoder_mask |= (1 << 13);
    if (caps.openh264)   encoder_mask |= (1 << 14);
    ui_state.encoder_caps_mask = encoder_mask;

    if (caps.qsv_h264) {
        ui_state.encoder_choice = 0;
        ui_state.encoder_backend = 2;
    } else if (caps.nvenc_h264) {
        ui_state.encoder_choice = 3;
        ui_state.encoder_backend = 0;
    } else if (caps.amf_h264) {
        ui_state.encoder_choice = 3;
        ui_state.encoder_backend = 1;
    } else if (caps.wmf_h264) {
        ui_state.encoder_choice = 4;
        ui_state.encoder_backend = 3;
    } else {
        ui_state.encoder_choice = 6;
        ui_state.encoder_backend = 3;
    }

    recorder_pipeline.cfg.encoder.preferred_backend = switch (ui_state.encoder_choice) {
        0 => .qsv,
        1 => .qsv,
        2 => .intel_msdk,
        3 => switch (ui_state.encoder_backend) { 0 => .nvenc, 1 => .amf, else => .auto },
        4 => .wmf,
        5 => .openh264,
        6 => .software,
        7 => .software,
        else => .auto,
    };
    if (ui_state.encoder_choice == 7) {
        recorder_pipeline.cfg.encoder.codec = .mjpeg;
    }
    recorder_pipeline.cfg.encoder.qsv_low_power = ui_state.qsv_low_power;
    recorder_pipeline.cfg.encoder.qsv_async_depth = @intCast(ui_state.qsv_async_depth);
    recorder_pipeline.cfg.encoder.wmf_scenario = @intCast(ui_state.wmf_scenario);
    recorder_pipeline.cfg.encoder.wmf_rate_control = @intCast(ui_state.wmf_rate_control);
    recorder_pipeline.cfg.encoder.wmf_quality = @intCast(ui_state.wmf_quality);
    recorder_pipeline.cfg.encoder.wmf_hw_encoding = ui_state.wmf_hw_encoding;
    recorder_pipeline.cfg.encoder.x264_tune = @intCast(ui_state.x264_tune);
    recorder_pipeline.cfg.encoder.x264_profile = @intCast(ui_state.x264_profile);
    recorder_pipeline.cfg.encoder.x264_threads = @intCast(ui_state.x264_threads);
    recorder_pipeline.cfg.encoder.openh264_slices = @intCast(ui_state.openh264_slices);
    recorder_pipeline.cfg.encoder.mjpeg_qscale = @intCast(ui_state.mjpeg_quality);
    recorder_pipeline.cfg.encoder.mjpeg_huffman = @intCast(ui_state.mjpeg_huffman);

    ui_state.show_overlay_indicator = true;
    ui_state.hotkey_start_stop_preset = 0; // F9
    ui_state.record_system_audio = cfg.audio.system_audio_enabled;
    ui_state.record_microphone = cfg.audio.mic_enabled;
    ui_state.system_volume = cfg.audio.system_audio_volume;
    ui_state.mic_volume = cfg.audio.mic_volume;
    ui_state.separate_audio_tracks = cfg.audio.separate_tracks;
    ui_state.save_separate_audio_file = cfg.audio.save_separate_audio_file;

    ui_state.low_end_mode = cfg.video.low_end_mode;
    ui_state.record_system_audio2 = cfg.audio.system_audio2_enabled;
    ui_state.selected_audio_output2 = @intCast(cfg.audio.selected_audio_output2);
    ui_state.system_volume2 = cfg.audio.system_audio2_volume;
    ui_state.record_microphone2 = cfg.audio.mic2_enabled;
    ui_state.selected_audio_input2 = @intCast(cfg.audio.selected_audio_input2);
    ui_state.mic_volume2 = cfg.audio.mic2_volume;
    ui_state.mic_noise_suppression = cfg.audio.mic_noise_suppression;
    ui_state.mic_ns_mode = @intCast(cfg.audio.mic_ns_mode);
    ui_state.mic_ns_strength = cfg.audio.mic_ns_strength;
    ui_state.mic_compressor = cfg.audio.mic_compressor;
    ui_state.mic_comp_amount = cfg.audio.mic_comp_amount;
    ui_state.mic_gain_db = cfg.audio.mic_gain_db;
    ui_state.sys_audio_mode = @intCast(cfg.audio.sys_audio_mode);
    ui_state.sys_target_pid = cfg.audio.sys_target_pid;
    ui_state.sys_clarity_filter = cfg.audio.sys_clarity_filter;
    ui_state.sys_compressor = cfg.audio.sys_compressor;
    ui_state.sys_comp_amount = cfg.audio.sys_comp_amount;
    ui_state.sys_gain_db = cfg.audio.sys_gain_db;

    ui_state.camera_enabled = cfg.camera.enabled;
    ui_state.camera_source_type = @intCast(cfg.camera.source_type);
    ui_state.camera_device_index = @intCast(cfg.camera.device_index);
    ui_state.camera_position = @intCast(cfg.camera.position);
    ui_state.camera_pos_x = cfg.camera.pos_x_pct;
    ui_state.camera_pos_y = cfg.camera.pos_y_pct;
    ui_state.camera_margin_px = @intCast(cfg.camera.margin_px);
    ui_state.camera_size_pct = cfg.camera.size_pct;
    ui_state.camera_aspect_ratio = @intCast(cfg.camera.aspect_ratio);
    ui_state.camera_shape = @intCast(cfg.camera.shape);
    ui_state.camera_corner_radius = cfg.camera.corner_radius;
    ui_state.camera_border_thickness = cfg.camera.border_thickness;
    ui_state.camera_border_color = cfg.camera.border_color_rgba;
    ui_state.camera_opacity = cfg.camera.opacity;
    ui_state.camera_mirror = cfg.camera.mirror_horizontal;
    ui_state.camera_flip_vertical = cfg.camera.flip_vertical;
    ui_state.camera_chroma_key = cfg.camera.chroma_key;
    ui_state.camera_chroma_color = cfg.camera.chroma_color_rgb;
    ui_state.camera_chroma_sim = cfg.camera.chroma_similarity;
    ui_state.camera_chroma_smooth = cfg.camera.chroma_smoothness;
    ui_state.camera_brightness = cfg.camera.brightness;
    ui_state.camera_contrast = cfg.camera.contrast;
    ui_state.camera_saturation = cfg.camera.saturation;
    ui_state.camera_sharpness = cfg.camera.sharpness;
    ui_state.camera_denoise = cfg.camera.denoise;
    ui_state.camera_color_filter = @intCast(cfg.camera.color_filter);
    ui_state.camera_vignette = cfg.camera.vignette;
    ui_state.camera_glow = cfg.camera.glow;
    if (cfg.camera.web_url.len > 0) {
        const copy_len = @min(cfg.camera.web_url.len, ui_state.camera_web_url.len - 1);
        @memcpy(ui_state.camera_web_url[0..copy_len], cfg.camera.web_url[0..copy_len]);
        ui_state.camera_web_url[copy_len] = 0;
    }

    ui_state.output_resolution = if (cfg.video.resolution_width == 1920 and cfg.video.resolution_height == 1080)
        1
    else if (cfg.video.resolution_width == 1280 and cfg.video.resolution_height == 720)
        2
    else if (cfg.video.resolution_width == 854 and cfg.video.resolution_height == 480)
        3
    else
        0;

    ui_state.color_range = switch (cfg.video.color_range) {
        .limited => 0,
        .full => 1,
    };

    ui_state.rate_control = switch (cfg.encoder.rate_control) {
        .vbr => 0,
        .cbr => 1,
        .cqp => 2,
        .crf => 2,
    };
    ui_state.quality_cqp = @intCast(cfg.encoder.quality_cqp);

    ui_state.target_bitrate_kbps = cfg.encoder.bitrate_kbps;
    ui_state.encoder_preset = switch (cfg.encoder.preset) {
        .ultra_fast => 0,
        .performance => 1,
        .balanced => 2,
        .quality => 3,
        else => 2,
    };
    ui_state.keyframe_interval_secs = @intCast(cfg.encoder.keyframe_interval_secs);

    // Copy output directory path into buffer or default to user Videos directory
    var default_dir: []const u8 = cfg.output.output_dir;
    var allocated_dir: ?[]u8 = null;
    defer if (allocated_dir) |d| allocator.free(d);

    if (default_dir.len == 0) {
        if (paths.getDefaultVideosPath(allocator)) |vpath| {
            allocated_dir = vpath;
            default_dir = vpath;
        } else |_| {
            default_dir = ".";
        }
    }

    const out_dir_len = @min(default_dir.len, ui_state.output_dir.len - 1);
    @memcpy(ui_state.output_dir[0..out_dir_len], default_dir[0..out_dir_len]);
    ui_state.output_dir[out_dir_len] = 0;

    var preview_backend: ?capture_backend.CaptureBackend = null;
    var preview_target = types.CaptureTarget{
        .capture_type = .entire_screen,
        .monitor_index = 0,
        .capture_cursor = true,
    };
    var last_preview_ms: u64 = 0;
    var last_meter_poll_ms: u64 = 0;
    var cached_idle_sys_peak: f32 = 0.0;
    var cached_idle_mic_peak: f32 = 0.0;
    var cached_idle_sys2_peak: f32 = 0.0;
    var cached_idle_mic2_peak: f32 = 0.0;
    defer if (preview_backend) |*pb| pb.deinit();

    const start_time = clock.MonotonicClock.nowNanos() / 1_000_000;

    while (window.pollEvents()) {
        const now_ms = clock.MonotonicClock.nowNanos() / 1_000_000;

        // Check headless timeout if running in automated test mode
        if (headless_test_ms) |timeout| {
            if (now_ms - start_time >= timeout) break;
        }

        // Global Hotkeys Check
        if (window.pollStartHotkey()) {
            if (recorder_pipeline.is_running.load(.monotonic)) {
                recorder_pipeline.stop();
            } else {
                ui_state.action_start_requested = true;
            }
        }
        if (window.pollPauseHotkey()) {
            ui_state.action_pause_toggle_requested = true;
        }

        // Idle Screen Preview Update (30 FPS when not recording)
        if (!recorder_pipeline.is_running.load(.monotonic) and !ui_state.low_end_mode and app_window.imgui_is_preview_enabled()) {
            if (now_ms - last_preview_ms >= 33) {
                last_preview_ms = now_ms;

                var current_target = types.CaptureTarget{
                    .capture_type = switch (ui_state.capture_type) {
                        1 => .window,
                        2 => .game,
                        else => .entire_screen,
                    },
                    .capture_cursor = ui_state.capture_cursor,
                };

                if (current_target.capture_type == .entire_screen) {
                    if (monitors.len > 0 and ui_state.selected_monitor < monitors.len) {
                        current_target.monitor_index = @intCast(ui_state.selected_monitor);
                        if (monitors[@intCast(ui_state.selected_monitor)].hmonitor) |hmon| {
                            current_target.monitor_handle = @intFromPtr(hmon);
                        }
                    }
                } else {
                    if (window_entries.windows.len > 0 and ui_state.selected_window < window_entries.windows.len) {
                        current_target.window_handle = window_entries.windows[@intCast(ui_state.selected_window)].hwnd;
                    }
                }

                const target_changed = (current_target.capture_type != preview_target.capture_type) or
                    (current_target.monitor_index != preview_target.monitor_index) or
                    (current_target.monitor_handle != preview_target.monitor_handle) or
                    (current_target.window_handle != preview_target.window_handle) or
                    (current_target.capture_cursor != preview_target.capture_cursor);

                if (target_changed and preview_backend != null) {
                    preview_backend.?.deinit();
                    preview_backend = null;
                }

                preview_target = current_target;

                if (preview_backend == null) {
                    preview_backend = capture_backend.CaptureBackend.init(preview_target) catch null;
                    if (preview_backend) |pb| {
                        ui_state.preview_width = @intCast(pb.width);
                        ui_state.preview_height = @intCast(pb.height);
                    }
                }

                if (preview_backend) |*pb| {
                    const now_ns = clock.MonotonicClock.nowNanos();
                    if (pb.acquireFrame(2, now_ns)) |maybe_frame| {
                        if (maybe_frame) |frame| {
                            ui_state.preview_width = @intCast(frame.width);
                            ui_state.preview_height = @intCast(frame.height);
                            app_window.imgui_update_preview_d3d11(frame.gpu_texture_ptr, @intCast(frame.width), @intCast(frame.height));
                        }
                    } else |_| {}
                }
            }
        } else if (preview_backend != null) {
            preview_backend.?.deinit();
            preview_backend = null;
        }

        // Handle Settings changes
        if (ui_state.action_settings_changed) {
            ui_state.action_settings_changed = false;
            recorder_pipeline.cfg.encoder.preferred_backend = switch (ui_state.encoder_choice) {
                0 => .qsv,
                1 => .qsv,
                2 => .intel_msdk,
                3 => switch (ui_state.encoder_backend) { 0 => .nvenc, 1 => .amf, else => .auto },
                4 => .wmf,
                5 => .openh264,
                6 => .software,
                7 => .software,
                else => .auto,
            };
            if (ui_state.encoder_choice == 7) {
                recorder_pipeline.cfg.encoder.codec = .mjpeg;
            } else if (ui_state.encoder_choice == 2) {
                recorder_pipeline.cfg.encoder.codec = switch (ui_state.intel_msdk_codec) {
                    1 => .hevc,
                    2 => .mjpeg,
                    else => .h264,
                };
            } else if (ui_state.encoder_choice == 4) {
                recorder_pipeline.cfg.encoder.codec = switch (ui_state.wmf_codec) {
                    1 => .hevc,
                    else => .h264,
                };
            } else if (ui_state.encoder_choice == 3) {
                recorder_pipeline.cfg.encoder.codec = switch (ui_state.ffmpeg_hw_codec) {
                    1 => .hevc,
                    2 => .av1,
                    else => .h264,
                };
            } else if (ui_state.encoder_choice == 1) {
                recorder_pipeline.cfg.encoder.codec = .hevc;
            } else {
                recorder_pipeline.cfg.encoder.codec = .h264;
            }
            recorder_pipeline.cfg.encoder.qsv_low_power = ui_state.qsv_low_power;
            recorder_pipeline.cfg.encoder.qsv_async_depth = @intCast(ui_state.qsv_async_depth);
            recorder_pipeline.cfg.encoder.wmf_scenario = @intCast(ui_state.wmf_scenario);
            recorder_pipeline.cfg.encoder.wmf_rate_control = @intCast(ui_state.wmf_rate_control);
            recorder_pipeline.cfg.encoder.wmf_quality = @intCast(ui_state.wmf_quality);
            recorder_pipeline.cfg.encoder.wmf_hw_encoding = ui_state.wmf_hw_encoding;
            recorder_pipeline.cfg.encoder.x264_tune = @intCast(ui_state.x264_tune);
            recorder_pipeline.cfg.encoder.x264_profile = @intCast(ui_state.x264_profile);
            recorder_pipeline.cfg.encoder.x264_threads = @intCast(ui_state.x264_threads);
            recorder_pipeline.cfg.encoder.openh264_slices = @intCast(ui_state.openh264_slices);
            recorder_pipeline.cfg.encoder.mjpeg_qscale = @intCast(ui_state.mjpeg_quality);
            recorder_pipeline.cfg.encoder.mjpeg_huffman = @intCast(ui_state.mjpeg_huffman);
            recorder_pipeline.cfg.encoder.rate_control = switch (ui_state.rate_control) {
                0 => .vbr,
                1 => .cbr,
                2 => .cqp,
                else => .vbr,
            };
            recorder_pipeline.cfg.encoder.quality_cqp = @intCast(ui_state.quality_cqp);
            recorder_pipeline.cfg.encoder.bitrate_kbps = ui_state.target_bitrate_kbps;
            recorder_pipeline.cfg.encoder.preset = switch (ui_state.encoder_preset) {
                0 => .ultra_fast,
                1 => .performance,
                2 => .balanced,
                3 => .quality,
                else => .balanced,
            };
            recorder_pipeline.cfg.encoder.keyframe_interval_secs = @intCast(ui_state.keyframe_interval_secs);
            recorder_pipeline.cfg.video.fps = @intCast(ui_state.target_fps);

            switch (ui_state.output_resolution) {
                1 => {
                    recorder_pipeline.cfg.video.resolution_width = 1920;
                    recorder_pipeline.cfg.video.resolution_height = 1080;
                },
                2 => {
                    recorder_pipeline.cfg.video.resolution_width = 1280;
                    recorder_pipeline.cfg.video.resolution_height = 720;
                },
                3 => {
                    recorder_pipeline.cfg.video.resolution_width = 854;
                    recorder_pipeline.cfg.video.resolution_height = 480;
                },
                else => {
                    recorder_pipeline.cfg.video.resolution_width = 0;
                    recorder_pipeline.cfg.video.resolution_height = 0;
                },
            }
            recorder_pipeline.cfg.video.color_range = switch (ui_state.color_range) {
                1 => .full,
                else => .limited,
            };
            recorder_pipeline.cfg.video.capture_cursor = ui_state.capture_cursor;

            recorder_pipeline.cfg.audio.system_audio_enabled = ui_state.record_system_audio;
            recorder_pipeline.cfg.audio.system_audio_volume = ui_state.system_volume;
            recorder_pipeline.cfg.audio.mic_enabled = ui_state.record_microphone;
            recorder_pipeline.cfg.audio.mic_volume = ui_state.mic_volume;
            recorder_pipeline.cfg.audio.separate_tracks = ui_state.separate_audio_tracks;
            recorder_pipeline.cfg.audio.save_separate_audio_file = ui_state.save_separate_audio_file;
            recorder_pipeline.cfg.audio.selected_audio_output = @intCast(ui_state.selected_audio_output);
            recorder_pipeline.cfg.audio.selected_audio_input = @intCast(ui_state.selected_audio_input);
            recorder_pipeline.cfg.video.low_end_mode = ui_state.low_end_mode;
            recorder_pipeline.cfg.audio.system_audio2_enabled = ui_state.record_system_audio2;
            recorder_pipeline.cfg.audio.selected_audio_output2 = @intCast(ui_state.selected_audio_output2);
            recorder_pipeline.cfg.audio.system_audio2_volume = ui_state.system_volume2;
            recorder_pipeline.cfg.audio.mic2_enabled = ui_state.record_microphone2;
            recorder_pipeline.cfg.audio.selected_audio_input2 = @intCast(ui_state.selected_audio_input2);
            recorder_pipeline.cfg.audio.mic2_volume = ui_state.mic_volume2;
            recorder_pipeline.cfg.audio.mic_noise_suppression = ui_state.mic_noise_suppression;
            recorder_pipeline.cfg.audio.mic_ns_mode = @intCast(ui_state.mic_ns_mode);
            recorder_pipeline.cfg.audio.mic_ns_strength = ui_state.mic_ns_strength;
            recorder_pipeline.cfg.audio.mic_compressor = ui_state.mic_compressor;
            recorder_pipeline.cfg.audio.mic_comp_amount = ui_state.mic_comp_amount;
            recorder_pipeline.cfg.audio.mic_gain_db = ui_state.mic_gain_db;
            recorder_pipeline.cfg.audio.sys_audio_mode = @intCast(ui_state.sys_audio_mode);
            recorder_pipeline.cfg.audio.sys_target_pid = ui_state.sys_target_pid;
            recorder_pipeline.cfg.audio.sys_clarity_filter = ui_state.sys_clarity_filter;
            recorder_pipeline.cfg.audio.sys_compressor = ui_state.sys_compressor;
            recorder_pipeline.cfg.audio.sys_comp_amount = ui_state.sys_comp_amount;
            recorder_pipeline.cfg.audio.sys_gain_db = ui_state.sys_gain_db;
            recorder_pipeline.cfg.camera.enabled = ui_state.camera_enabled;
            recorder_pipeline.cfg.camera.source_type = @intCast(ui_state.camera_source_type);
            recorder_pipeline.cfg.camera.device_index = @intCast(ui_state.camera_device_index);
            recorder_pipeline.cfg.camera.position = @intCast(ui_state.camera_position);
            recorder_pipeline.cfg.camera.pos_x_pct = ui_state.camera_pos_x;
            recorder_pipeline.cfg.camera.pos_y_pct = ui_state.camera_pos_y;
            recorder_pipeline.cfg.camera.margin_px = @intCast(ui_state.camera_margin_px);
            recorder_pipeline.cfg.camera.size_pct = ui_state.camera_size_pct;
            recorder_pipeline.cfg.camera.aspect_ratio = @intCast(ui_state.camera_aspect_ratio);
            recorder_pipeline.cfg.camera.shape = @intCast(ui_state.camera_shape);
            recorder_pipeline.cfg.camera.corner_radius = ui_state.camera_corner_radius;
            recorder_pipeline.cfg.camera.border_thickness = ui_state.camera_border_thickness;
            recorder_pipeline.cfg.camera.border_color_rgba = ui_state.camera_border_color;
            recorder_pipeline.cfg.camera.opacity = ui_state.camera_opacity;
            recorder_pipeline.cfg.camera.mirror_horizontal = ui_state.camera_mirror;
            recorder_pipeline.cfg.camera.flip_vertical = ui_state.camera_flip_vertical;
            recorder_pipeline.cfg.camera.chroma_key = ui_state.camera_chroma_key;
            recorder_pipeline.cfg.camera.chroma_color_rgb = ui_state.camera_chroma_color;
            recorder_pipeline.cfg.camera.chroma_similarity = ui_state.camera_chroma_sim;
            recorder_pipeline.cfg.camera.chroma_smoothness = ui_state.camera_chroma_smooth;
            recorder_pipeline.cfg.camera.brightness = ui_state.camera_brightness;
            recorder_pipeline.cfg.camera.contrast = ui_state.camera_contrast;
            recorder_pipeline.cfg.camera.saturation = ui_state.camera_saturation;
            recorder_pipeline.cfg.camera.sharpness = ui_state.camera_sharpness;
            recorder_pipeline.cfg.camera.denoise = ui_state.camera_denoise;
            recorder_pipeline.cfg.camera.color_filter = @intCast(ui_state.camera_color_filter);
            recorder_pipeline.cfg.camera.vignette = ui_state.camera_vignette;
            recorder_pipeline.cfg.camera.glow = ui_state.camera_glow;
            recorder_pipeline.cfg.encoder.container = switch (ui_state.container_format) {
                1 => .mp4,
                2 => .mov,
                3 => .webm,
                4 => .wmv,
                5 => .flv,
                6 => .f4v,
                7 => .avchd,
                else => .mkv,
            };
        }

        // Handle UI actions
        if (ui_state.action_refresh_windows_requested) {
            ui_state.action_refresh_windows_requested = false;
            window_entries.refresh();
            ui_state.window_names = window_entries.names.ptr;
            ui_state.window_count = @intCast(window_entries.names.len);
            if (ui_state.selected_window >= @as(c_int, @intCast(window_entries.names.len))) {
                ui_state.selected_window = 0;
            }
        }

        if (ui_state.action_start_requested) {
            ui_state.action_start_requested = false;
            if (!recorder_pipeline.is_running.load(.monotonic)) {
                // Free idle screen preview backend so DXGI Desktop Duplication and GPU resources
                // are completely available for the recording pipeline without 0x80070005 (Access Denied) collision
                if (preview_backend) |*pb| {
                    pb.deinit();
                    preview_backend = null;
                }
                // Ensure latest UI options are synchronized to pipeline config
                recorder_pipeline.cfg.video.capture_cursor = ui_state.capture_cursor;
                recorder_pipeline.cfg.video.fps = @intCast(ui_state.target_fps);
                switch (ui_state.output_resolution) {
                    1 => {
                        recorder_pipeline.cfg.video.resolution_width = 1920;
                        recorder_pipeline.cfg.video.resolution_height = 1080;
                    },
                    2 => {
                        recorder_pipeline.cfg.video.resolution_width = 1280;
                        recorder_pipeline.cfg.video.resolution_height = 720;
                    },
                    3 => {
                        recorder_pipeline.cfg.video.resolution_width = 854;
                        recorder_pipeline.cfg.video.resolution_height = 480;
                    },
                    else => {
                        recorder_pipeline.cfg.video.resolution_width = 0;
                        recorder_pipeline.cfg.video.resolution_height = 0;
                    },
                }
                recorder_pipeline.cfg.video.color_range = switch (ui_state.color_range) {
                    1 => .full,
                    else => .limited,
                };
                recorder_pipeline.cfg.audio.system_audio_enabled = ui_state.record_system_audio;
                recorder_pipeline.cfg.audio.system_audio_volume = ui_state.system_volume;
                recorder_pipeline.cfg.audio.mic_enabled = ui_state.record_microphone;
                recorder_pipeline.cfg.audio.mic_volume = ui_state.mic_volume;
                recorder_pipeline.cfg.audio.separate_tracks = ui_state.separate_audio_tracks;
                recorder_pipeline.cfg.audio.save_separate_audio_file = ui_state.save_separate_audio_file;
                recorder_pipeline.cfg.audio.selected_audio_output = @intCast(ui_state.selected_audio_output);
                recorder_pipeline.cfg.audio.selected_audio_input = @intCast(ui_state.selected_audio_input);
                recorder_pipeline.cfg.video.low_end_mode = ui_state.low_end_mode;
                recorder_pipeline.cfg.audio.system_audio2_enabled = ui_state.record_system_audio2;
                recorder_pipeline.cfg.audio.selected_audio_output2 = @intCast(ui_state.selected_audio_output2);
                recorder_pipeline.cfg.audio.system_audio2_volume = ui_state.system_volume2;
                recorder_pipeline.cfg.audio.mic2_enabled = ui_state.record_microphone2;
                recorder_pipeline.cfg.audio.selected_audio_input2 = @intCast(ui_state.selected_audio_input2);
                recorder_pipeline.cfg.audio.mic2_volume = ui_state.mic_volume2;
                recorder_pipeline.cfg.audio.mic_noise_suppression = ui_state.mic_noise_suppression;
                recorder_pipeline.cfg.audio.mic_ns_mode = @intCast(ui_state.mic_ns_mode);
                recorder_pipeline.cfg.audio.mic_ns_strength = ui_state.mic_ns_strength;
                recorder_pipeline.cfg.audio.mic_compressor = ui_state.mic_compressor;
                recorder_pipeline.cfg.audio.mic_comp_amount = ui_state.mic_comp_amount;
                recorder_pipeline.cfg.audio.mic_gain_db = ui_state.mic_gain_db;
                recorder_pipeline.cfg.audio.sys_audio_mode = @intCast(ui_state.sys_audio_mode);
                recorder_pipeline.cfg.audio.sys_target_pid = ui_state.sys_target_pid;
                recorder_pipeline.cfg.audio.sys_clarity_filter = ui_state.sys_clarity_filter;
                recorder_pipeline.cfg.audio.sys_compressor = ui_state.sys_compressor;
                recorder_pipeline.cfg.audio.sys_comp_amount = ui_state.sys_comp_amount;
                recorder_pipeline.cfg.audio.sys_gain_db = ui_state.sys_gain_db;
                recorder_pipeline.cfg.camera.enabled = ui_state.camera_enabled;
                recorder_pipeline.cfg.camera.source_type = @intCast(ui_state.camera_source_type);
                recorder_pipeline.cfg.camera.device_index = @intCast(ui_state.camera_device_index);
                recorder_pipeline.cfg.camera.position = @intCast(ui_state.camera_position);
                recorder_pipeline.cfg.camera.pos_x_pct = ui_state.camera_pos_x;
                recorder_pipeline.cfg.camera.pos_y_pct = ui_state.camera_pos_y;
                recorder_pipeline.cfg.camera.margin_px = @intCast(ui_state.camera_margin_px);
                recorder_pipeline.cfg.camera.size_pct = ui_state.camera_size_pct;
                recorder_pipeline.cfg.camera.aspect_ratio = @intCast(ui_state.camera_aspect_ratio);
                recorder_pipeline.cfg.camera.shape = @intCast(ui_state.camera_shape);
                recorder_pipeline.cfg.camera.corner_radius = ui_state.camera_corner_radius;
                recorder_pipeline.cfg.camera.border_thickness = ui_state.camera_border_thickness;
                recorder_pipeline.cfg.camera.border_color_rgba = ui_state.camera_border_color;
                recorder_pipeline.cfg.camera.opacity = ui_state.camera_opacity;
                recorder_pipeline.cfg.camera.mirror_horizontal = ui_state.camera_mirror;
                recorder_pipeline.cfg.camera.flip_vertical = ui_state.camera_flip_vertical;
                recorder_pipeline.cfg.camera.chroma_key = ui_state.camera_chroma_key;
                recorder_pipeline.cfg.camera.chroma_color_rgb = ui_state.camera_chroma_color;
                recorder_pipeline.cfg.camera.chroma_similarity = ui_state.camera_chroma_sim;
                recorder_pipeline.cfg.camera.chroma_smoothness = ui_state.camera_chroma_smooth;
                recorder_pipeline.cfg.camera.brightness = ui_state.camera_brightness;
                recorder_pipeline.cfg.camera.contrast = ui_state.camera_contrast;
                recorder_pipeline.cfg.camera.saturation = ui_state.camera_saturation;
                recorder_pipeline.cfg.camera.sharpness = ui_state.camera_sharpness;
                recorder_pipeline.cfg.camera.denoise = ui_state.camera_denoise;
                recorder_pipeline.cfg.camera.color_filter = @intCast(ui_state.camera_color_filter);
                recorder_pipeline.cfg.camera.vignette = ui_state.camera_vignette;
                recorder_pipeline.cfg.camera.glow = ui_state.camera_glow;
                recorder_pipeline.cfg.encoder.container = switch (ui_state.container_format) {
                    1 => .mp4,
                    2 => .mov,
                    3 => .webm,
                    4 => .wmv,
                    5 => .flv,
                    6 => .f4v,
                    7 => .avchd,
                    else => .mkv,
                };

                var target = types.CaptureTarget{
                    .capture_cursor = ui_state.capture_cursor,
                };

                if (ui_state.capture_type == 0) {
                    target.capture_type = .entire_screen;
                    target.monitor_index = @intCast(ui_state.selected_monitor);
                    if (monitors.len > 0 and ui_state.selected_monitor < monitors.len) {
                        if (monitors[@intCast(ui_state.selected_monitor)].hmonitor) |hmon| {
                            target.monitor_handle = @intFromPtr(hmon);
                        }
                    }
                } else if (ui_state.capture_type == 1) {
                    target.capture_type = .window;
                    if (window_entries.windows.len > 0 and ui_state.selected_window < window_entries.windows.len) {
                        target.window_handle = window_entries.windows[@intCast(ui_state.selected_window)].hwnd;
                    }
                } else {
                    target.capture_type = .game;
                    if (window_entries.windows.len > 0 and ui_state.selected_window < window_entries.windows.len) {
                        target.window_handle = window_entries.windows[@intCast(ui_state.selected_window)].hwnd;
                    }
                }

                var dir_slice: []const u8 = std.mem.sliceTo(&ui_state.output_dir, 0);
                dir_slice = std.mem.trim(u8, dir_slice, " \t\r\n");

                if (dir_slice.len > 0) {
                    ensureDirExists(dir_slice);
                }

                const ext = switch (ui_state.container_format) {
                    1 => "mp4",
                    2 => "mov",
                    3 => "webm",
                    4 => "wmv",
                    5 => "flv",
                    6 => "f4v",
                    7 => "m2ts",
                    else => "mkv",
                };

                var out_file_buf: [512]u8 = undefined;
                const out_file = if (dir_slice.len > 0) blk: {
                    if (dir_slice[dir_slice.len - 1] == '\\' or dir_slice[dir_slice.len - 1] == '/') {
                        break :blk std.fmt.bufPrint(&out_file_buf, "{s}LifeScreen_Recording_{d}.{s}\x00", .{ dir_slice, now_ms, ext }) catch "LifeScreen_Recording.mkv\x00";
                    } else {
                        break :blk std.fmt.bufPrint(&out_file_buf, "{s}\\{s}_{d}.{s}\x00", .{ dir_slice, "LifeScreen_Recording", now_ms, ext }) catch "LifeScreen_Recording.mkv\x00";
                    }
                } else std.fmt.bufPrint(&out_file_buf, "LifeScreen_Recording_{d}.{s}\x00", .{ now_ms, ext }) catch "LifeScreen_Recording.mkv\x00";

                const path_no_null = out_file[0 .. out_file.len - 1];
                const lp_len = @min(path_no_null.len, ui_state.last_recorded_path.len - 1);
                @memcpy(ui_state.last_recorded_path[0..lp_len], path_no_null[0..lp_len]);
                ui_state.last_recorded_path[lp_len] = 0;

                recorder_pipeline.stream_enabled = ui_state.stream_enabled;
                recorder_pipeline.stream_record_local = ui_state.stream_record_local;
                recorder_pipeline.stream_url_len = 0;
                if (ui_state.stream_enabled) {
                    const url_s = std.mem.trim(u8, std.mem.sliceTo(&ui_state.stream_url, 0), " \t\r\n");
                    const key_s = std.mem.trim(u8, std.mem.sliceTo(&ui_state.stream_key, 0), " \t\r\n");
                    const combined = if (key_s.len > 0) blk: {
                        if (url_s.len > 0 and url_s[url_s.len - 1] == '/') {
                            break :blk std.fmt.bufPrint(&recorder_pipeline.stream_url, "{s}{s}\x00", .{ url_s, key_s }) catch "";
                        } else {
                            break :blk std.fmt.bufPrint(&recorder_pipeline.stream_url, "{s}/{s}\x00", .{ url_s, key_s }) catch "";
                        }
                    } else std.fmt.bufPrint(&recorder_pipeline.stream_url, "{s}\x00", .{url_s}) catch "";
                    if (combined.len > 1) {
                        recorder_pipeline.stream_url_len = combined.len - 1;
                    }
                    if (ui_state.stream_bitrate_kbps >= 1000) {
                        recorder_pipeline.cfg.encoder.bitrate_kbps = @intCast(ui_state.stream_bitrate_kbps);
                        recorder_pipeline.cfg.encoder.rate_control = .cbr;
                    }
                }

                recorder_pipeline.start(target, path_no_null) catch |err| {
                    std.log.err("Failed to start recording: {s}", .{@errorName(err)});
                };
            }
        }

        if (ui_state.action_stop_requested) {
            ui_state.action_stop_requested = false;
            if (recorder_pipeline.is_running.load(.monotonic)) {
                recorder_pipeline.stop();
            }
        }

        if (ui_state.action_pause_toggle_requested) {
            ui_state.action_pause_toggle_requested = false;
            if (recorder_pipeline.is_running.load(.monotonic)) {
                const cur_pause = recorder_pipeline.is_paused.load(.monotonic);
                recorder_pipeline.is_paused.store(!cur_pause, .release);
            }
        }

        if (ui_state.action_language_changed) {
            ui_state.action_language_changed = false;
            const lang_code: []const u8 = switch (ui_state.language) {
                1 => "uk",
                2 => "zh",
                3 => "de",
                4 => "fr",
                5 => "pl",
                6 => "pt-BR",
                7 => "zh-TW",
                8 => "ja",
                9 => "ko",
                10 => "ro-MD",
                11 => "ro",
                12 => "es",
                13 => "nb",
                14 => "en-GB",
                15 => "hi",
                16 => "ar",
                17 => "he",
                else => "en",
            };
            recorder_pipeline.cfg.language = lang_code;
            const base_lang: i18n.Language = switch (ui_state.language) {
                1 => .uk,
                2, 7 => .zh,
                3 => .de,
                4 => .fr,
                5 => .pl,
                else => .en,
            };
            i18n.I18n.global.setLanguage(base_lang);
        }

        if (ui_state.action_open_folder_requested) {
            ui_state.action_open_folder_requested = false;
            var dir_slice: []const u8 = std.mem.sliceTo(&ui_state.output_dir, 0);
            dir_slice = std.mem.trim(u8, dir_slice, " \t\r\n");
            if (dir_slice.len > 0) {
                ensureDirExists(dir_slice);
            }
            const dir_z: [*:0]const u8 = @ptrCast(&ui_state.output_dir);
            _ = ShellExecuteA(null, "open", dir_z, null, null, 1);
        }

        // Update live stats from pipeline
        const snap = global_stats.readSnapshot();
        ui_state.state = @intFromEnum(snap.state);
        ui_state.stream_is_live = recorder_pipeline.stream_live.load(.monotonic);
        ui_state.duration_sec = @as(f64, @floatFromInt(snap.duration_nanos)) / 1e9;
        ui_state.file_bytes = snap.file_bytes;
        if (ui_state.duration_sec > 0.1) {
            const sec_u64: u64 = @intFromFloat(ui_state.duration_sec);
            if (sec_u64 > 0) {
                ui_state.bitrate_kbps = @intCast((snap.file_bytes * 8) / (sec_u64 * 1000));
            } else {
                ui_state.bitrate_kbps = 0;
            }
            ui_state.current_fps = @as(f32, @floatFromInt(snap.encoded_frames)) / @as(f32, @floatCast(ui_state.duration_sec));
        } else {
            ui_state.bitrate_kbps = 0;
            ui_state.current_fps = 0.0;
        }
        ui_state.captured_frames = snap.captured_frames;
        ui_state.encoded_frames = snap.encoded_frames;
        ui_state.dropped_frames = snap.dropped_frames;

        const should_poll_idle_meters = (snap.state != .recording) and (now_ms - last_meter_poll_ms >= 66);
        if (should_poll_idle_meters) {
            last_meter_poll_ms = now_ms;
            if (ui_state.record_system_audio) {
                cached_idle_sys_peak = wasapi.getDevicePeak(0, @intCast(ui_state.selected_audio_output));
            }
            if (ui_state.record_microphone) {
                cached_idle_mic_peak = wasapi.getDevicePeak(1, @intCast(ui_state.selected_audio_input));
            }
            if (ui_state.record_system_audio2) {
                cached_idle_sys2_peak = wasapi.getDevicePeak(0, @intCast(ui_state.selected_audio_output2));
            }
            if (ui_state.record_microphone2) {
                cached_idle_mic2_peak = wasapi.getDevicePeak(1, @intCast(ui_state.selected_audio_input2));
            }
        }

        var sys_peak: f32 = 0.0;
        if (ui_state.record_system_audio) {
            sys_peak = if (snap.state == .recording) snap.audio_peak_system else cached_idle_sys_peak;
        }
        ui_state.sys_audio_level = @min(1.0, sys_peak * ui_state.system_volume);

        var mic_peak: f32 = 0.0;
        if (ui_state.record_microphone) {
            mic_peak = if (snap.state == .recording) snap.audio_peak_mic else cached_idle_mic_peak;
        }
        ui_state.mic_audio_level = @min(1.0, mic_peak * ui_state.mic_volume);

        var sys2_peak: f32 = 0.0;
        if (ui_state.record_system_audio2) {
            sys2_peak = if (snap.state == .recording) snap.audio_peak_system else cached_idle_sys2_peak;
        }
        ui_state.sys_audio_level2 = @min(1.0, sys2_peak * ui_state.system_volume2);

        var mic2_peak: f32 = 0.0;
        if (ui_state.record_microphone2) {
            mic2_peak = if (snap.state == .recording) snap.audio_peak_mic else cached_idle_mic2_peak;
        }
        ui_state.mic_audio_level2 = @min(1.0, mic2_peak * ui_state.mic_volume2);

        // Render Frame
        window.beginFrame();
        window.renderUi(&ui_state);
        window.present();
    }
}
