//! LifeScreen - High Performance Screen, Window, and Game Recorder.
const std = @import("std");
const builtin = @import("builtin");
const lifescreen = @import("lifescreen");

const log = std.log.scoped(.main);
const is_windows = builtin.os.tag == .windows;

const win32 = if (is_windows) struct {
    extern "kernel32" fn GetCommandLineA() callconv(.winapi) [*:0]const u8;
    extern "kernel32" fn AttachConsole(dwProcessId: u32) callconv(.winapi) i32;
    extern "kernel32" fn GlobalMemoryStatusEx(lpBuffer: *MEMORYSTATUSEX) callconv(.winapi) i32;
    extern "winmm" fn timeBeginPeriod(uPeriod: u32) callconv(.winapi) u32;
    extern "winmm" fn timeEndPeriod(uPeriod: u32) callconv(.winapi) u32;
    extern "user32" fn SetProcessDPIAware() callconv(.winapi) i32;
    extern "user32" fn SetProcessDpiAwarenessContext(value: isize) callconv(.winapi) i32;
    extern "kernel32" fn SetUnhandledExceptionFilter(filter: ?*const fn (*EXCEPTION_POINTERS) callconv(.winapi) i32) callconv(.winapi) ?*anyopaque;
    extern "kernel32" fn CreateFileA(lpFileName: [*:0]const u8, dwDesiredAccess: u32, dwShareMode: u32, lpSecurityAttributes: ?*anyopaque, dwCreationDisposition: u32, dwFlagsAndAttributes: u32, hTemplateFile: ?*anyopaque) callconv(.winapi) ?*anyopaque;
    extern "kernel32" fn WriteFile(hFile: *anyopaque, lpBuffer: [*]const u8, nNumberOfBytesToWrite: u32, lpNumberOfBytesWritten: *u32, lpOverlapped: ?*anyopaque) callconv(.winapi) i32;
    extern "kernel32" fn CloseHandle(hObject: *anyopaque) callconv(.winapi) i32;
    extern "kernel32" fn GetTickCount64() callconv(.winapi) u64;
} else struct {};

const EXCEPTION_RECORD = extern struct {
    ExceptionCode: u32,
    ExceptionFlags: u32,
    ExceptionRecord: ?*EXCEPTION_RECORD,
    ExceptionAddress: ?*anyopaque,
    NumberParameters: u32,
    ExceptionInformation: [15]usize,
};

const EXCEPTION_POINTERS = extern struct {
    ExceptionRecord: ?*EXCEPTION_RECORD,
    ContextRecord: ?*anyopaque,
};

var g_crash_log_path: [512]u8 = @splat(0);

fn crashExceptionFilter(info: *EXCEPTION_POINTERS) callconv(.winapi) i32 {
    if (!is_windows) return 0;
    const path_z: [*:0]const u8 = if (g_crash_log_path[0] != 0) @ptrCast(&g_crash_log_path) else "lifescreen_crash.log";
    const h = win32.CreateFileA(path_z, 0x40000000, 1, null, 2, 0x80, null);
    if (h) |file| {
        const invalid: ?*anyopaque = @ptrFromInt(std.math.maxInt(usize));
        if (file != invalid) {
            var buf: [256]u8 = undefined;
            const code: u32 = if (info.ExceptionRecord) |r| r.ExceptionCode else 0;
            const addr: usize = if (info.ExceptionRecord) |r| @intFromPtr(r.ExceptionAddress) else 0;
            const tick: u64 = win32.GetTickCount64();
            const msg = std.fmt.bufPrint(&buf, "LifeScreen crash\r\nExceptionCode: 0x{X:0>8}\r\nAddress: 0x{X}\r\nUptimeMs: {d}\r\n", .{ code, addr, tick }) catch "LifeScreen crash\r\n";
            var written: u32 = 0;
            _ = win32.WriteFile(file, msg.ptr, @intCast(msg.len), &written, null);
            _ = win32.CloseHandle(file);
        }
    }
    return 0;
}

const MEMORYSTATUSEX = extern struct {
    dwLength: u32,
    dwMemoryLoad: u32,
    ullTotalPhys: u64,
    ullAvailPhys: u64,
    ullTotalPageFile: u64,
    ullAvailPageFile: u64,
    ullTotalVirtual: u64,
    ullAvailVirtual: u64,
    ullAvailExtendedVirtual: u64,
};

pub fn main() !void {
    if (is_windows) {
        _ = win32.AttachConsole(0xFFFFFFFF); // Attach to parent console if invoked from CLI
        _ = win32.SetProcessDpiAwarenessContext(-4);
        _ = win32.SetProcessDPIAware();
        _ = win32.SetUnhandledExceptionFilter(&crashExceptionFilter);

        _ = win32.timeBeginPeriod(1);
    }
    defer if (is_windows) {
        _ = win32.timeEndPeriod(1);
    };

    const allocator = std.heap.smp_allocator;

    var threaded_io = std.Io.Threaded.init(allocator, .{});
    const io = threaded_io.io();

    log.info("==================================================", .{});
    log.info("  LifeScreen v0.1.0-alpha ({s}-{s})  ", .{ @tagName(builtin.os.tag), @tagName(builtin.cpu.arch) });
    log.info("==================================================", .{});

    // 1. Probe available video encoders
    const caps = lifescreen.encoder.EncoderCapabilities.probe();
    log.info("Probing Hardware Encoders:", .{});
    log.info("  * NVIDIA NVENC: H264={any}, HEVC={any}, AV1={any}", .{ caps.nvenc_h264, caps.nvenc_hevc, caps.nvenc_av1 });
    log.info("  * AMD AMF:      H264={any}, HEVC={any}, AV1={any}", .{ caps.amf_h264, caps.amf_hevc, caps.amf_av1 });
    log.info("  * Intel QSV:    H264={any}, HEVC={any}, AV1={any}", .{ caps.qsv_h264, caps.qsv_hevc, caps.qsv_av1 });
    log.info("  * Software:     x264={any}, x265={any}", .{ caps.sw_x264, caps.sw_x265 });

    // 2. Load configuration
    const config_dir = try lifescreen.paths.getConfigDirPath(allocator);
    defer allocator.free(config_dir);

    if (is_windows) {
        if (std.fmt.bufPrint(&g_crash_log_path, "{s}\\lifescreen_crash.log\x00", .{config_dir})) |_| {} else |_| {}
    }

    const config_file = try std.fs.path.join(allocator, &[_][]const u8{ config_dir, "config.json" });
    defer allocator.free(config_file);

    var arena = std.heap.ArenaAllocator.init(allocator);
    defer arena.deinit();

    var cfg = lifescreen.storage.loadFromFile(arena.allocator(), io, config_file);

    if (cfg.video.low_end_auto_detect and !cfg.video.low_end_mode) {
        var total_ram_gb: f64 = 0;
        if (is_windows) {
            var mem_status = std.mem.zeroes(MEMORYSTATUSEX);
            mem_status.dwLength = @sizeOf(MEMORYSTATUSEX);
            if (win32.GlobalMemoryStatusEx(&mem_status) != 0) {
                total_ram_gb = @as(f64, @floatFromInt(mem_status.ullTotalPhys)) / (1024.0 * 1024.0 * 1024.0);
            }
        }
        const cpu_cores = std.Thread.getCpuCount() catch 4;
        if ((total_ram_gb > 0 and total_ram_gb <= 3.0) or cpu_cores <= 2) {
            cfg.video.low_end_mode = true;
            cfg.video.resolution_width = 1920;
            cfg.video.resolution_height = 1080;
            cfg.video.fps = 30;
            log.info("Weak hardware detected ({d:.1} GB RAM, {d} cores): enabling Low-End PC Mode (1080p 30 FPS)", .{ total_ram_gb, cpu_cores });
        }
    }

    // Auto-select fastest hardware encoder and next-gen codec (Prioritizing AV1 on RTX 40/50, Arc, RDNA3/4)
    if (cfg.video.low_end_mode) {
        if (caps.qsv_h264) {
            cfg.encoder.preferred_backend = .qsv;
            cfg.encoder.codec = .h264;
            cfg.encoder.qsv_low_power = true;
            cfg.encoder.qsv_async_depth = 4;
        } else if (caps.wmf_h264) {
            cfg.encoder.preferred_backend = .wmf;
            cfg.encoder.codec = .h264;
            cfg.encoder.wmf_hw_encoding = true;
        } else if (caps.nvenc_h264) {
            cfg.encoder.preferred_backend = .nvenc;
            cfg.encoder.codec = .h264;
        } else if (caps.amf_h264) {
            cfg.encoder.preferred_backend = .amf;
            cfg.encoder.codec = .h264;
        } else {
            cfg.encoder.preferred_backend = .software;
            cfg.encoder.codec = .h264;
        }
    } else if (caps.nvenc_av1 or caps.nvenc_hevc or caps.nvenc_h264) {
        cfg.encoder.preferred_backend = .nvenc;
        if (caps.nvenc_av1) {
            cfg.encoder.codec = .av1;
            log.info("Auto-selected Next-Gen Hardware AV1 (NVIDIA NVENC AV1)", .{});
        }
    } else if (caps.qsv_av1 or caps.qsv_hevc or caps.qsv_h264) {
        cfg.encoder.preferred_backend = .qsv;
        if (caps.qsv_av1) {
            cfg.encoder.codec = .av1;
            log.info("Auto-selected Next-Gen Hardware AV1 (Intel QSV AV1)", .{});
        }
    } else if (caps.amf_av1 or caps.amf_hevc or caps.amf_h264) {
        cfg.encoder.preferred_backend = .amf;
        if (caps.amf_av1) {
            cfg.encoder.codec = .av1;
            log.info("Auto-selected Next-Gen Hardware AV1 (AMD AMF AV1)", .{});
        }
    } else if (caps.wmf_h264 or caps.wmf_hevc) {
        cfg.encoder.preferred_backend = .wmf;
        log.info("Auto-selected Windows Media Foundation hardware encoder (integrated GPU offload)", .{});
    } else {
        cfg.encoder.preferred_backend = .software;
    }

    log.info("Active encoder configuration: backend={s}, codec={s}, rate_control={s}, CQP={d}, FPS={d}", .{
        @tagName(cfg.encoder.preferred_backend),
        @tagName(cfg.encoder.codec),
        @tagName(cfg.encoder.rate_control),
        cfg.encoder.quality_cqp,
        cfg.video.fps,
    });

    // 3. Initialize i18n
    var i18n = &lifescreen.i18n.I18n.global;
    i18n.setLanguage(lifescreen.i18n.Language.fromCode(cfg.language));
    log.info("Locale: {s} - {s}", .{ i18n.current_lang.displayName(), i18n.get("status_recording") });

    if (is_windows) {
        // 4. Enumerate Monitors and Test DXGI Capture
        log.info("Enumerating Display Monitors...", .{});
        const monitors = lifescreen.monitor_list.enumerateMonitors(allocator) catch &[_]lifescreen.monitor_list.MonitorInfo{};
        defer if (monitors.len > 0) allocator.free(monitors);
        for (monitors, 0..) |mon, idx| {
            log.info("  [{d}] {s} ({d}x{d}) on {s} (primary={any})", .{
                idx,
                mon.getName(),
                mon.width,
                mon.height,
                mon.getAdapterName(),
                mon.is_primary,
            });
        }

        log.info("Testing DXGI Desktop Duplication on primary monitor...", .{});
        var test_cap = lifescreen.dxgi.DxgiCapture.init(0, true) catch |err| {
            log.warn("DXGI Capture test init failed: {s} (running headless or RDP?)", .{@errorName(err)});
            return;
        };
        log.info("DXGI Desktop Duplication initialized: resolution={d}x{d}", .{ test_cap.width, test_cap.height });
        test_cap.deinit();

        // 5. Enumerate Active Windows for Window Capture
        log.info("Enumerating Active Windows for WGC capture...", .{});
        const windows = lifescreen.window_list.enumerateWindows(allocator) catch &[_]lifescreen.window_list.WindowInfo{};
        defer if (windows.len > 0) allocator.free(windows);
        var shown_wins: usize = 0;
        for (windows) |win| {
            if (shown_wins < 5) {
                log.info("  * [HWND 0x{x}] '{s}' ({s}, {d}x{d})", .{
                    win.hwnd,
                    win.getTitle(),
                    win.getProcessName(),
                    win.width,
                    win.height,
                });
                shown_wins += 1;
            }
        }
        if (windows.len > 5) {
            log.info("  * ... and {d} more active windows", .{windows.len - 5});
        }

        // 6. Test WASAPI Audio Loopback
        log.info("Testing WASAPI Loopback system audio capture...", .{});
        var test_audio = lifescreen.wasapi.WasapiCapture.initLoopback(null) catch |err| {
            log.warn("WASAPI test init failed: {s}", .{@errorName(err)});
            return;
        };
        log.info("WASAPI Loopback initialized: {d} Hz, {d} channels, float={any}", .{
            test_audio.sample_rate,
            test_audio.channels,
            test_audio.is_float,
        });
        test_audio.deinit();

        // 7. Check launch mode: interactive GUI vs headless test
        const cmd_line_raw = win32.GetCommandLineA();
        const cmd_line = std.mem.span(cmd_line_raw);

        const headless_mode = (std.mem.indexOf(u8, cmd_line, "--headless") != null);
        const ui_test_mode = (std.mem.indexOf(u8, cmd_line, "--ui-test") != null);

        if (ui_test_mode) {
            log.info("Running UI verification mode (2000 ms)...", .{});
            try lifescreen.ui.runUi(allocator, cfg, 2000);
            log.info("UI test run finished successfully!", .{});
            return;
        }

        if (headless_mode) {
            log.info("Running headless automated pipeline test...", .{});
            var global_stats: lifescreen.stats.AtomicStats = .{};
            var cmd_queue = lifescreen.command.CommandQueue.init();
            var recorder_pipeline = lifescreen.pipeline.Pipeline.init(allocator, cfg, &global_stats, &cmd_queue);

            const test_output_filename = "test_screen_recording.mkv";
            var test_secs: u32 = 2;
            if (std.mem.indexOf(u8, cmd_line, "--headless-secs=")) |pos| {
                const rest = cmd_line[pos + "--headless-secs=".len ..];
                var end: usize = 0;
                while (end < rest.len and rest[end] >= '0' and rest[end] <= '9') : (end += 1) {}
                test_secs = std.fmt.parseInt(u32, rest[0..end], 10) catch 2;
                if (test_secs == 0) test_secs = 2;
            }
            const test_pause = (std.mem.indexOf(u8, cmd_line, "--headless-pause") != null);
            log.info("Starting live recording to '{s}' for {d} seconds (pause test={any})...", .{ test_output_filename, test_secs, test_pause });

            try recorder_pipeline.start(.{ .capture_type = .entire_screen }, test_output_filename);
            if (test_pause) {
                const half_ms = test_secs * 500;
                lifescreen.clock.sleepMs(half_ms);
                recorder_pipeline.is_paused.store(true, .release);
                lifescreen.clock.sleepMs(2000);
                recorder_pipeline.is_paused.store(false, .release);
                lifescreen.clock.sleepMs(test_secs * 1000 - half_ms);
            } else {
                lifescreen.clock.sleepMs(test_secs * 1000);
            }
            recorder_pipeline.stop();

            const final_stats = global_stats.readSnapshot();
            log.info("==================================================", .{});
            log.info("Recording Finished Successfully!", .{});
            log.info("  * Output file:     {s}", .{test_output_filename});
            log.info("  * Duration:        {d:.2} seconds", .{@as(f64, @floatFromInt(final_stats.duration_nanos)) / 1e9});
            log.info("  * Frames Captured: {d}", .{final_stats.captured_frames});
            log.info("  * Frames Encoded:  {d}", .{final_stats.encoded_frames});
            log.info("  * Dropped Frames:  {d}", .{final_stats.dropped_frames});
            log.info("  * File Bytes:      {d} KB", .{final_stats.file_bytes / 1024});
            log.info("==================================================", .{});
            return;
        }

        // Default: Launch interactive native UI
        log.info("Launching LifeScreen Native UI (Dear ImGui + DirectX 11)...", .{});
        try lifescreen.ui.runUi(allocator, cfg, null);
        log.info("LifeScreen exited cleanly.", .{});
    } else {
        log.info("==================================================", .{});
        log.info("LifeScreen v0.1.0-alpha for {s}", .{@tagName(builtin.os.tag)});
        log.info("Hardware acceleration and core video engine initialized.", .{});
        log.info("Native Wayland/PipeWire (Linux) and ScreenCaptureKit (macOS) backends are in active development.", .{});
        log.info("==================================================", .{});
    }
}
