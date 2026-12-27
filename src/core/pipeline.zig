const std = @import("std");
const types = @import("types.zig");
const stats = @import("stats.zig");
const command = @import("command.zig");
const ring_buffer = @import("ring_buffer.zig");
const clock = @import("clock.zig");
const config = @import("../config/config.zig");
const audio_dsp = @import("audio_dsp.zig");

const capture_backend = @import("../platform/windows/capture_backend.zig");
const injector = @import("../platform/windows/hook/injector.zig");
const wasapi = @import("../platform/windows/wasapi_audio.zig");
const encoder = @import("../encoders/ffmpeg_encoder.zig");
const muxer = @import("../encoders/muxer.zig");
const wav_writer = @import("../encoders/wav_writer.zig");
const app_window = @import("../ui/app_window.zig");

extern fn process_audio_open(target_pid: u32, exclude_process: bool) callconv(.c) ?*anyopaque;
extern fn process_audio_read(handle: ?*anyopaque, out_samples: [*]f32, max_floats: u32, out_peak: *f32) callconv(.c) u32;
extern fn process_audio_is_lost(handle: ?*anyopaque) callconv(.c) bool;
extern fn process_audio_close(handle: ?*anyopaque) callconv(.c) void;

const log = std.log.scoped(.pipeline);
const THREAD_PRIORITY_HIGHEST = 2;
const THREAD_PRIORITY_ABOVE_NORMAL = 1;
const THREAD_PRIORITY_NORMAL = 0;
const THREAD_PRIORITY_BELOW_NORMAL = -1;
const THREAD_PRIORITY_LOWEST = -2;

extern "kernel32" fn SetThreadPriority(hThread: ?*anyopaque, nPriority: i32) callconv(.winapi) i32;
extern "kernel32" fn GetCurrentThread() callconv(.winapi) ?*anyopaque;
extern "kernel32" fn CreateEventW(lpEventAttributes: ?*anyopaque, bManualReset: i32, bInitialState: i32, lpName: ?[*:0]const u16) callconv(.winapi) ?*anyopaque;
extern "kernel32" fn SetEvent(hEvent: *anyopaque) callconv(.winapi) i32;
extern "kernel32" fn WaitForSingleObject(hHandle: *anyopaque, dwMilliseconds: u32) callconv(.winapi) u32;
extern "kernel32" fn CloseHandle(hObject: *anyopaque) callconv(.winapi) i32;
extern "kernel32" fn LoadLibraryA(lpLibFileName: [*:0]const u8) callconv(.winapi) ?*anyopaque;
extern "kernel32" fn GetProcAddress(hModule: *anyopaque, lpProcName: [*:0]const u8) callconv(.winapi) ?*const anyopaque;
extern "user32" fn OpenInputDesktop(dwFlags: u32, fInherit: i32, dwDesiredAccess: u32) callconv(.winapi) ?*anyopaque;
extern "user32" fn SetThreadDesktop(hDesktop: ?*anyopaque) callconv(.winapi) i32;
extern "user32" fn CloseDesktop(hDesktop: ?*anyopaque) callconv(.winapi) i32;

const AvSetMmThreadCharacteristicsFn = *const fn (TaskName: [*:0]const u8, TaskIndex: *u32) callconv(.winapi) ?*anyopaque;
const AvRevertMmThreadCharacteristicsFn = *const fn (AvrtHandle: *anyopaque) callconv(.winapi) i32;

var g_avrt_loaded: std.atomic.Value(bool) = .init(false);
var g_av_set_mm: ?AvSetMmThreadCharacteristicsFn = null;
var g_av_revert_mm: ?AvRevertMmThreadCharacteristicsFn = null;

fn enterMmcss(task_name: [*:0]const u8) ?*anyopaque {
    if (!g_avrt_loaded.load(.acquire)) {
        if (LoadLibraryA("avrt.dll")) |mod| {
            if (GetProcAddress(mod, "AvSetMmThreadCharacteristicsA")) |p1| {
                g_av_set_mm = @ptrCast(p1);
            }
            if (GetProcAddress(mod, "AvRevertMmThreadCharacteristics")) |p2| {
                g_av_revert_mm = @ptrCast(p2);
            }
        }
        g_avrt_loaded.store(true, .release);
    }
    if (g_av_set_mm) |set_fn| {
        var idx: u32 = 0;
        return set_fn(task_name, &idx);
    }
    return null;
}

fn leaveMmcss(handle: ?*anyopaque) void {
    if (handle) |h| {
        if (g_av_revert_mm) |rev_fn| {
            _ = rev_fn(h);
        }
    }
}

pub const Pipeline = struct {
    pub const FrameRing = ring_buffer.SpscRingBuffer(types.VideoFrame, 16);

    allocator: std.mem.Allocator,
    cfg: config.Config,
    stats: *stats.AtomicStats,
    cmd_queue: *command.CommandQueue,
    master_start_nanos: u64 = 0,
    audio_ready: std.atomic.Value(bool) = .init(false),
    clock_started: std.atomic.Value(bool) = .init(false),
    is_running: std.atomic.Value(bool) = .init(false),
    is_paused: std.atomic.Value(bool) = .init(false),
    capture_active: std.atomic.Value(bool) = .init(false),
    encoder_active: std.atomic.Value(bool) = .init(false),
    audio_active: std.atomic.Value(bool) = .init(false),
    pause_offset_ns: std.atomic.Value(u64) = .init(0),
    pause_begin_ns: std.atomic.Value(u64) = .init(0),

    // Threads
    capture_thread: ?std.Thread = null,
    encoder_thread: ?std.Thread = null,
    audio_thread: ?std.Thread = null,

    frame_ring: FrameRing = .init(),
    frame_ready_event: ?*anyopaque = null,
    active_target_pid: u32 = 0,

    // Pipeline engine objects
    cap: ?capture_backend.CaptureBackend = null,
    enc: ?encoder.FfmpegEncoder = null,
    mux: ?muxer.Muxer = null,
    stream_mux: ?muxer.Muxer = null,
    wav_out: ?wav_writer.WavWriter = null,
    stream_enabled: bool = false,
    stream_record_local: bool = true,
    stream_url: [512]u8 = @splat(0),
    stream_url_len: usize = 0,
    stream_live: std.atomic.Value(bool) = .init(false),

    output_path: [260]u8 = undefined,
    output_path_len: usize = 0,

    pub fn init(allocator: std.mem.Allocator, cfg: config.Config, global_stats: *stats.AtomicStats, cmd_queue: *command.CommandQueue) Pipeline {
        return .{
            .allocator = allocator,
            .cfg = cfg,
            .stats = global_stats,
            .cmd_queue = cmd_queue,
        };
    }

    pub fn start(self: *Pipeline, target: types.CaptureTarget, output_file: []const u8) !void {
        if (self.is_running.load(.monotonic)) return;

        const copy_len = @min(output_file.len, self.output_path.len - 1);
        @memcpy(self.output_path[0..copy_len], output_file[0..copy_len]);
        self.output_path[copy_len] = 0;
        self.output_path_len = copy_len;

        self.stats.reset();
        self.stats.state.store(.starting, .release);
        errdefer self.stats.state.store(.idle, .release);

        self.frame_ring.reset();
        self.active_target_pid = if (target.window_handle) |hw|
            injector.getProcessIdFromHwnd(@ptrFromInt(hw))
        else
            0;

        // 1. Initialize Capture Backend (DXGI for screen, WGC for window/monitor)
        var capture = try capture_backend.CaptureBackend.init(target);
        errdefer capture.deinit();

        // 2. Determine output dimensions (scaled if requested, e.g. 720p for low-end PCs)
        var enc_width = capture.width;
        var enc_height = capture.height;
        if (self.cfg.video.resolution_width > 0 and self.cfg.video.resolution_height > 0) {
            enc_width = self.cfg.video.resolution_width;
            enc_height = self.cfg.video.resolution_height;
        }

        var enc_cfg = self.cfg;
        enc_cfg.video.capture_cursor = self.cfg.video.capture_cursor and (capture.backend_type != .wgc);

        var video_enc = try encoder.FfmpegEncoder.init(
            enc_cfg,
            enc_width,
            enc_height,
            capture.width,
            capture.height,
            capture.getD3DDevice(),
            capture.getD3DContext(),
            onPacketEncoded,
            self,
        );
        errdefer video_enc.deinit();

        const out_path_z: [*:0]const u8 = @ptrCast(&self.output_path);
        const audio_source_count: u32 =
            @as(u32, @intFromBool(self.cfg.audio.system_audio_enabled)) +
            @as(u32, @intFromBool(self.cfg.audio.system_audio2_enabled)) +
            @as(u32, @intFromBool(self.cfg.audio.mic_enabled)) +
            @as(u32, @intFromBool(self.cfg.audio.mic2_enabled));
        const has_audio = audio_source_count > 0;
        const individual_track_count: u32 = if (self.cfg.audio.separate_tracks) audio_source_count else 0;
        var mkv_mux: ?muxer.Muxer = null;
        if (!self.stream_enabled or self.stream_record_local) {
            mkv_mux = try muxer.Muxer.init(
                out_path_z,
                video_enc.handle,
                has_audio,
                individual_track_count,
                self.cfg.audio.audio_bitrate_kbps,
            );
        }
        errdefer if (mkv_mux) |*m| m.deinit();

        var live_stream_mux: ?muxer.Muxer = null;
        self.stream_live.store(false, .release);
        if (self.stream_enabled and self.stream_url_len > 0) {
            const url_z: [*:0]const u8 = @ptrCast(&self.stream_url);
            if (muxer.Muxer.initStream(url_z, video_enc.handle, self.cfg.audio.audio_bitrate_kbps)) |sm| {
                live_stream_mux = sm;
                self.stream_live.store(true, .release);
                log.info("Live stream connected successfully", .{});
            } else |err| {
                log.warn("Failed to connect live stream: {s}", .{@errorName(err)});
                if (mkv_mux == null) {
                    return err;
                }
            }
        }
        errdefer if (live_stream_mux) |*sm| sm.deinit();

        var wav_out_inst: ?wav_writer.WavWriter = null;
        if (self.cfg.audio.save_separate_audio_file) {
            var wav_path_buf: [512]u8 = undefined;
            const stem = if (std.mem.lastIndexOfScalar(u8, self.output_path[0..copy_len], '.')) |idx|
                self.output_path[0..idx]
            else
                self.output_path[0..copy_len];
            if (std.fmt.bufPrint(&wav_path_buf, "{s}_system.wav\x00", .{stem})) |wp| {
                const wp_z: [*:0]const u8 = @ptrCast(wp.ptr);
                if (wav_writer.WavWriter.create(wp_z, 48000, 2)) |w| {
                    wav_out_inst = w;
                    log.info("Initialized standalone WAV file: {s}", .{wp[0 .. wp.len - 1]});
                } else |err| {
                    log.warn("Failed to create standalone WAV audio file: {s}", .{@errorName(err)});
                }
            } else |_| {}
        }

        self.cap = capture;
        self.enc = video_enc;
        self.mux = mkv_mux;
        self.stream_mux = live_stream_mux;
        self.wav_out = wav_out_inst;
        self.frame_ready_event = CreateEventW(null, 0, 0, null);

        clock.enableHighResolutionTimer();
        self.audio_ready.store(false, .release);
        self.clock_started.store(false, .release);
        self.master_start_nanos = clock.MonotonicClock.nowNanos();
        self.pause_offset_ns.store(0, .release);
        self.pause_begin_ns.store(0, .release);

        self.is_running.store(true, .release);
        self.is_paused.store(false, .release);
        self.capture_active.store(true, .release);
        self.encoder_active.store(true, .release);
        self.audio_active.store(true, .release);

        // Spawn Pipeline Threads
        self.capture_thread = try std.Thread.spawn(.{}, captureWorker, .{self});
        self.encoder_thread = try std.Thread.spawn(.{}, encoderWorker, .{self});
        self.audio_thread = try std.Thread.spawn(.{}, audioWorker, .{self});

        self.stats.state.store(.recording, .release);
        log.info("Pipeline started successfully: recording to {s}", .{self.output_path[0..copy_len]});
    }

    pub fn stop(self: *Pipeline) void {
        if (!self.is_running.swap(false, .acq_rel)) return;
        self.stats.state.store(.stopping, .release);

        self.is_paused.store(false, .release);
        self.pause_begin_ns.store(0, .release);
        self.capture_active.store(false, .release);
        self.audio_active.store(false, .release);
        if (self.capture_thread) |t| t.join();
        self.capture_thread = null;
        if (self.audio_thread) |t| t.join();
        self.audio_thread = null;

        self.encoder_active.store(false, .release);
        if (self.frame_ready_event) |ev| {
            _ = SetEvent(ev);
        }
        if (self.encoder_thread) |t| t.join();
        self.encoder_thread = null;
        if (self.frame_ready_event) |ev| {
            _ = CloseHandle(ev);
            self.frame_ready_event = null;
        }

        clock.disableHighResolutionTimer();

        // Waterfall Phase 3: Finalize container & standalone audio
        if (self.wav_out) |*w| w.close();
        self.wav_out = null;

        if (self.stream_mux) |*sm| sm.deinit();
        if (self.mux) |*m| m.deinit();
        if (self.enc) |*e| e.deinit();
        if (self.cap) |*c| c.deinit();

        self.stream_mux = null;
        self.stream_live.store(false, .release);
        self.mux = null;
        self.enc = null;
        self.cap = null;

        self.stats.state.store(.idle, .release);
        log.info("Pipeline stopped and finalized.", .{});
    }

    fn onPacketEncoded(user_data: ?*anyopaque, packet: *const encoder.EncodedPacket) callconv(.c) void {
        const self: *Pipeline = @ptrCast(@alignCast(user_data.?));
        if (self.mux) |*m| {
            m.writeVideoPacket(packet) catch |err| {
                log.warn("Muxer write video failed: {s}", .{@errorName(err)});
            };
            _ = self.stats.file_bytes.fetchAdd(packet.size, .monotonic);
        }
        if (self.stream_mux) |*sm| {
            sm.writeVideoPacket(packet) catch {
                self.stream_live.store(false, .release);
            };
            if (self.mux == null) {
                _ = self.stats.file_bytes.fetchAdd(packet.size, .monotonic);
            }
        }
        _ = self.stats.encoded_frames.fetchAdd(1, .monotonic);
    }

    fn mediaElapsedNs(self: *const Pipeline, now_ns: u64) u64 {
        const begin = self.pause_begin_ns.load(.acquire);
        const ref_ns = if (begin != 0) begin else now_ns;
        const base = if (ref_ns > self.master_start_nanos) ref_ns - self.master_start_nanos else 0;
        const off = self.pause_offset_ns.load(.acquire);
        return if (base > off) base - off else 0;
    }

    fn captureWorker(self: *Pipeline) void {
        const mmcss = enterMmcss("Games");
        defer leaveMmcss(mmcss);
        _ = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        const input_desk = OpenInputDesktop(0, 0, 0x01FF);
        if (input_desk) |desk| {
            _ = SetThreadDesktop(desk);
        }
        defer if (input_desk) |desk| {
            _ = CloseDesktop(desk);
        };
        const safe_fps: u64 = if (self.cfg.video.fps > 0) self.cfg.video.fps else 60;
        const frame_interval_ns = std.time.ns_per_s / safe_fps;
        var frame_idx: u64 = 0;
        var last_valid_frame: ?types.VideoFrame = null;

        var warmup_tries: u32 = 0;
        while (warmup_tries < 10 and self.capture_active.load(.acquire)) : (warmup_tries += 1) {
            if (self.cap) |*c| {
                if (c.acquireFrame(5, 0) catch null) |f| {
                    last_valid_frame = f;
                    break;
                }
            }
            clock.sleepMs(5);
        }

        var wait_audio: u32 = 0;
        while (!self.audio_ready.load(.acquire) and wait_audio < 300 and self.capture_active.load(.acquire)) : (wait_audio += 1) {
            clock.sleepMs(1);
        }

        self.master_start_nanos = clock.MonotonicClock.nowNanos();
        self.clock_started.store(true, .release);
        var next_target_time = self.master_start_nanos + frame_interval_ns;

        if (last_valid_frame) |first_frame| {
            var f0 = first_frame;
            f0.pts_nanos = 0;
            f0.frame_index = 0;
            f0.is_repeat = false;
            last_valid_frame = f0;
            _ = self.stats.captured_frames.fetchAdd(1, .monotonic);
            if (self.frame_ring.tryPush(f0)) {
                if (self.frame_ready_event) |ev| _ = SetEvent(ev);
            }
            frame_idx = 1;
        }

        while (self.capture_active.load(.acquire)) {
            if (self.is_paused.load(.monotonic)) {
                if (self.pause_begin_ns.load(.acquire) == 0) {
                    self.pause_begin_ns.store(clock.MonotonicClock.nowNanos(), .release);
                }
                clock.sleepMs(5);
                continue;
            }
            const paused_at = self.pause_begin_ns.load(.acquire);
            if (paused_at != 0) {
                const resume_ns = clock.MonotonicClock.nowNanos();
                const paused_for = if (resume_ns > paused_at) resume_ns - paused_at else 0;
                _ = self.pause_offset_ns.fetchAdd(paused_for, .acq_rel);
                self.pause_begin_ns.store(0, .release);
                next_target_time = resume_ns + frame_interval_ns;
            }

            clock.sleepPreciseUntil(next_target_time);

            const now_ns = clock.MonotonicClock.nowNanos();
            const media_ns = self.mediaElapsedNs(now_ns);
            self.stats.duration_nanos.store(media_ns, .monotonic);
            var slot = (media_ns + frame_interval_ns / 2) / frame_interval_ns;
            if (slot < frame_idx) slot = frame_idx;
            const grid_pts_nanos = slot * frame_interval_ns;

            const maybe_frame = if (self.cap) |*c| c.acquireFrame(1, grid_pts_nanos) catch |err| blk: {
                log.warn("Capture frame error: {s}", .{@errorName(err)});
                break :blk null;
            } else null;

            if (maybe_frame) |frame| {
                last_valid_frame = frame;
                _ = self.stats.captured_frames.fetchAdd(1, .monotonic);

                if (app_window.imgui_camera_is_enabled()) {
                    if (frame.gpu_texture_ptr) |tex| {
                        app_window.imgui_camera_composite_d3d11(tex, @intCast(frame.width), @intCast(frame.height));
                    }
                }

                if (slot % 2 == 0 and !self.cfg.video.low_end_mode and app_window.imgui_is_preview_enabled()) {
                    app_window.imgui_update_preview_d3d11(frame.gpu_texture_ptr, @intCast(frame.width), @intCast(frame.height));
                }

                while (self.frame_ring.available() >= 5) {
                    _ = self.frame_ring.tryPop();
                    _ = self.stats.dropped_frames.fetchAdd(1, .monotonic);
                }

                if (!self.frame_ring.tryPush(frame)) {
                    _ = self.stats.dropped_frames.fetchAdd(1, .monotonic);
                } else if (self.frame_ready_event) |ev| {
                    _ = SetEvent(ev);
                }
                frame_idx = slot + 1;
            } else if (last_valid_frame) |prev| {
                if (self.frame_ring.available() < 2) {
                    var repeat_frame = prev;
                    repeat_frame.pts_nanos = grid_pts_nanos;
                    repeat_frame.frame_index = slot;
                    repeat_frame.is_repeat = true;

                    last_valid_frame.?.pts_nanos = grid_pts_nanos;
                    _ = self.stats.captured_frames.fetchAdd(1, .monotonic);
                    if (!self.frame_ring.tryPush(repeat_frame)) {
                        _ = self.stats.dropped_frames.fetchAdd(1, .monotonic);
                    } else if (self.frame_ready_event) |ev| {
                        _ = SetEvent(ev);
                    }
                    frame_idx = slot + 1;
                }
            }

            const current_now = clock.MonotonicClock.nowNanos();
            if (current_now >= next_target_time + (frame_interval_ns * 2)) {
                const missed = (current_now - next_target_time) / frame_interval_ns;
                next_target_time += (missed + 1) * frame_interval_ns;
            } else {
                next_target_time += frame_interval_ns;
            }
        }
    }

    fn encoderWorker(self: *Pipeline) void {
        const mmcss = enterMmcss("Games");
        defer leaveMmcss(mmcss);
        _ = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

        while (self.encoder_active.load(.acquire) or self.frame_ring.available() > 0) {
            var processed_any = false;
            while (self.frame_ring.tryPop()) |frame| {
                processed_any = true;
                if (frame.is_repeat) {
                    if (self.enc) |*e| {
                        e.repeatLastFrame(frame.pts_nanos) catch {};
                    }
                } else if (frame.gpu_texture_ptr) |tex| {
                    if (self.enc) |*e| {
                        e.sendD3D11Texture(tex, frame.pts_nanos) catch |err| {
                            log.warn("Send D3D11 texture failed: {s}", .{@errorName(err)});
                        };
                    }
                }
            }
            if (!processed_any and self.encoder_active.load(.acquire)) {
                if (self.frame_ready_event) |ev| {
                    _ = WaitForSingleObject(ev, 8);
                } else {
                    clock.sleepMs(1);
                }
            }
        }

        if (self.enc) |*e| {
            e.flush();
        }
    }

    const AudioFifo = struct {
        buffer: [16384]f32 = undefined,
        head: usize = 0,
        tail: usize = 0,
        count: usize = 0,

        fn write(self: *AudioFifo, samples: []const f32) void {
            const even_len = samples.len & ~@as(usize, 1);
            for (samples[0..even_len]) |s| {
                if (self.count >= self.buffer.len) {
                    self.head = (self.head + 2) % self.buffer.len;
                    self.count -= 2;
                }
                self.buffer[self.tail] = s;
                self.tail = (self.tail + 1) % self.buffer.len;
                self.count += 1;
            }
        }

        fn discard(self: *AudioFifo, num: usize) void {
            const n = @min(num, self.count) & ~@as(usize, 1);
            self.head = (self.head + n) % self.buffer.len;
            self.count -= n;
        }

        fn read(self: *AudioFifo, out: []f32) usize {
            const even_out = out.len & ~@as(usize, 1);
            const to_read = @min(even_out, self.count) & ~@as(usize, 1);
            for (0..to_read) |i| {
                out[i] = self.buffer[self.head];
                self.head = (self.head + 1) % self.buffer.len;
            }
            self.count -= to_read;
            return to_read;
        }

        fn padZeros(self: *AudioFifo, num_zeros: usize) void {
            const even_zeros = num_zeros & ~@as(usize, 1);
            for (0..even_zeros) |_| {
                if (self.count >= self.buffer.len) break;
                self.buffer[self.tail] = 0.0;
                self.tail = (self.tail + 1) % self.buffer.len;
                self.count += 1;
            }
        }
    };

    const MAX_AUDIO_SOURCES = 4;
    const SOURCE_MIX_TRACK = 0;
    const MIX_SAMPLE_RATE: u32 = 48000;
    const AUDIO_GAP_FILL_FRAMES: u64 = 1920;
    const AUDIO_LEAD_LIMIT_FRAMES: u64 = 2400;
    const AUDIO_BACKLOG_TRIM_FLOATS: usize = 9600;
    const AUDIO_BACKLOG_KEEP_FLOATS: usize = 3840;

    const LinearResampler = struct {
        prev_l: f32 = 0.0,
        prev_r: f32 = 0.0,
        pos: f64 = 0.0,
        primed: bool = false,

        fn process(self: *LinearResampler, src: []const f32, src_rate: u32, dst: []f32, dst_rate: u32) u32 {
            const frames = src.len / 2;
            if (frames == 0) return 0;
            if (src_rate == dst_rate) {
                const n = @min(frames * 2, dst.len);
                @memcpy(dst[0..n], src[0..n]);
                return @intCast(n);
            }
            if (!self.primed) {
                self.prev_l = src[0];
                self.prev_r = src[1];
                self.pos = 1.0;
                self.primed = true;
            }
            const step = @as(f64, @floatFromInt(src_rate)) / @as(f64, @floatFromInt(dst_rate));
            const max_out = dst.len / 2;
            var out: usize = 0;
            while (out < max_out) {
                const i: usize = @intFromFloat(self.pos);
                if (i >= frames) break;
                const frac: f32 = @floatCast(self.pos - @as(f64, @floatFromInt(i)));
                const l0 = if (i == 0) self.prev_l else src[(i - 1) * 2];
                const r0 = if (i == 0) self.prev_r else src[(i - 1) * 2 + 1];
                const l1 = src[i * 2];
                const r1 = src[i * 2 + 1];
                dst[out * 2] = l0 + (l1 - l0) * frac;
                dst[out * 2 + 1] = r0 + (r1 - r0) * frac;
                out += 1;
                self.pos += step;
            }
            self.pos -= @as(f64, @floatFromInt(frames));
            if (self.pos < 0.0) self.pos = 0.0;
            self.prev_l = src[(frames - 1) * 2];
            self.prev_r = src[(frames - 1) * 2 + 1];
            return @intCast(out * 2);
        }
    };

    const AudioSource = struct {
        is_mic: bool = false,
        enabled: bool = false,
        device_index: u32 = 0,
        volume: f32 = 1.0,
        track: i32 = -1,
        peak: f32 = 0.0,
        capture: ?wasapi.WasapiCapture = null,
        proc_capture: ?*anyopaque = null,
        next_retry_ns: u64 = 0,
        use_proc_mode: bool = false,
        proc_pid: u32 = 0,
        proc_exclude: bool = false,
        fifo: AudioFifo = .{},
        resampler: LinearResampler = .{},
        dsp: audio_dsp.VoiceChain = audio_dsp.VoiceChain.init(48000.0),
        sys_dsp: audio_dsp.SystemChain = audio_dsp.SystemChain.init(48000.0),
        buffer: [8192]f32 = undefined,
        resample_buffer: [24576]f32 = undefined,
    };

    fn audioWorker(self: *Pipeline) void {
        const mmcss = enterMmcss("Pro Audio");
        defer leaveMmcss(mmcss);
        _ = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

        var sources: [MAX_AUDIO_SOURCES]AudioSource = .{
            .{
                .enabled = self.cfg.audio.system_audio_enabled,
                .device_index = self.cfg.audio.selected_audio_output,
                .volume = self.cfg.audio.system_audio_volume,
            },
            .{
                .is_mic = false,
                .enabled = self.cfg.audio.system_audio2_enabled,
                .device_index = self.cfg.audio.selected_audio_output2,
                .volume = self.cfg.audio.system_audio2_volume,
            },
            .{
                .is_mic = true,
                .enabled = self.cfg.audio.mic_enabled,
                .device_index = self.cfg.audio.selected_audio_input,
                .volume = self.cfg.audio.mic_volume,
            },
            .{
                .is_mic = true,
                .enabled = self.cfg.audio.mic2_enabled,
                .device_index = self.cfg.audio.selected_audio_input2,
                .volume = self.cfg.audio.mic2_volume,
            },
        };

        var next_track: i32 = 1;
        for (&sources) |*src| {
            if (src.enabled and self.cfg.audio.separate_tracks) {
                src.track = next_track;
                next_track += 1;
            }
        }

        for (&sources, 0..) |*src, s_idx| {
            if (!src.enabled) continue;

            if (s_idx == 0 and !src.is_mic and (self.cfg.audio.sys_audio_mode == 1 or self.cfg.audio.sys_audio_mode == 2)) {
                const chosen_pid = if (self.cfg.audio.sys_target_pid != 0)
                    self.cfg.audio.sys_target_pid
                else
                    self.active_target_pid;
                if (chosen_pid != 0) {
                    const exclude = (self.cfg.audio.sys_audio_mode == 2);
                    if (process_audio_open(chosen_pid, exclude)) |ph| {
                        src.proc_capture = ph;
                        src.use_proc_mode = true;
                        src.proc_pid = chosen_pid;
                        src.proc_exclude = exclude;
                        src.sys_dsp = audio_dsp.SystemChain.init(48000.0);
                        src.sys_dsp.configureSystemChain(
                            48000.0,
                            self.cfg.audio.sys_clarity_filter,
                            self.cfg.audio.sys_compressor,
                            self.cfg.audio.sys_comp_amount,
                            self.cfg.audio.sys_gain_db,
                            src.volume,
                        );
                        log.info("Per-Process WASAPI Audio active for PID {d} (exclude={any})", .{ chosen_pid, exclude });
                        continue;
                    }
                }
            }

            const cap = if (src.is_mic)
                wasapi.WasapiCapture.initCapture(src.device_index)
            else
                wasapi.WasapiCapture.initLoopback(src.device_index);
            if (cap) |c| {
                src.capture = c;
                if (src.is_mic) {
                    src.dsp = audio_dsp.VoiceChain.init(@floatFromInt(c.sample_rate));
                    src.dsp.configureMicChainEx(
                        @floatFromInt(c.sample_rate),
                        self.cfg.audio.mic_noise_suppression,
                        self.cfg.audio.mic_ns_mode,
                        self.cfg.audio.mic_ns_strength,
                        self.cfg.audio.mic_compressor,
                        self.cfg.audio.mic_comp_amount,
                        self.cfg.audio.mic_gain_db,
                        src.volume,
                    );
                } else {
                    src.sys_dsp = audio_dsp.SystemChain.init(@floatFromInt(c.sample_rate));
                    src.sys_dsp.configureSystemChain(
                        @floatFromInt(c.sample_rate),
                        self.cfg.audio.sys_clarity_filter,
                        self.cfg.audio.sys_compressor,
                        self.cfg.audio.sys_comp_amount,
                        self.cfg.audio.sys_gain_db,
                        src.volume,
                    );
                }
            } else |err| {
                src.enabled = false;
                src.track = -1;
                log.warn("WASAPI {s} source {d} not available: {s}", .{
                    if (src.is_mic) "mic" else "loopback",
                    src.device_index,
                    @errorName(err),
                });
            }
        }
        defer for (&sources) |*src| {
            if (src.proc_capture) |ph| process_audio_close(ph);
            if (src.capture) |*cap| cap.deinit();
        };

        for (&sources) |*src| {
            if (src.proc_capture) |ph| {
                while (process_audio_read(ph, &src.buffer, @intCast(src.buffer.len), &src.peak) > 0) {}
            } else if (src.capture) |*c| {
                while (c.readSamples(&src.buffer, &src.peak) > 0) {}
            }
        }
        self.audio_ready.store(true, .release);
        while (!self.clock_started.load(.acquire) and self.audio_active.load(.acquire)) {
            clock.sleepMs(1);
        }

        var total_frames_written: u64 = 0;
        const sample_rate: u64 = MIX_SAMPLE_RATE;

        var chunk_src: [MAX_AUDIO_SOURCES][2048]f32 = undefined;
        var chunk_mix: [2048]f32 = undefined;
        var chunk_sys: [2048]f32 = undefined;
        var chunk_mic: [2048]f32 = undefined;

        var prev_audio_cfg = self.cfg.audio;

        while (self.audio_active.load(.acquire)) {
            var did_read = false;
            if (self.is_paused.load(.monotonic) or self.pause_begin_ns.load(.acquire) != 0) {
                for (&sources) |*src| {
                    if (!src.enabled) continue;
                    if (src.proc_capture) |ph| {
                        while (process_audio_read(ph, &src.buffer, @intCast(src.buffer.len), &src.peak) > 0) {}
                    } else if (src.capture) |*c| {
                        while (c.readSamples(&src.buffer, &src.peak) > 0) {}
                    }
                    src.fifo.discard(src.fifo.count);
                    src.resampler = .{};
                }
                self.stats.audio_peak_system.store(0, .monotonic);
                self.stats.audio_peak_mic.store(0, .monotonic);
                clock.sleepMs(5);
                continue;
            }
            const now_ns = clock.MonotonicClock.nowNanos();
            const elapsed_ns = self.mediaElapsedNs(now_ns);
            const expected_frames = (elapsed_ns * sample_rate) / std.time.ns_per_s;
            const max_allowed_frames = expected_frames + AUDIO_LEAD_LIMIT_FRAMES;

            const cur_audio_cfg = self.cfg.audio;
            const dsp_changed = (cur_audio_cfg.mic_noise_suppression != prev_audio_cfg.mic_noise_suppression) or
                (cur_audio_cfg.mic_ns_mode != prev_audio_cfg.mic_ns_mode) or
                (cur_audio_cfg.mic_ns_strength != prev_audio_cfg.mic_ns_strength) or
                (cur_audio_cfg.mic_compressor != prev_audio_cfg.mic_compressor) or
                (cur_audio_cfg.mic_comp_amount != prev_audio_cfg.mic_comp_amount) or
                (cur_audio_cfg.mic_gain_db != prev_audio_cfg.mic_gain_db) or
                (cur_audio_cfg.mic_volume != prev_audio_cfg.mic_volume) or
                (cur_audio_cfg.mic2_volume != prev_audio_cfg.mic2_volume) or
                (cur_audio_cfg.sys_clarity_filter != prev_audio_cfg.sys_clarity_filter) or
                (cur_audio_cfg.sys_compressor != prev_audio_cfg.sys_compressor) or
                (cur_audio_cfg.sys_comp_amount != prev_audio_cfg.sys_comp_amount) or
                (cur_audio_cfg.sys_gain_db != prev_audio_cfg.sys_gain_db) or
                (cur_audio_cfg.system_audio_volume != prev_audio_cfg.system_audio_volume) or
                (cur_audio_cfg.system_audio2_volume != prev_audio_cfg.system_audio2_volume);
            if (dsp_changed) {
                prev_audio_cfg = cur_audio_cfg;
            }

            sources[0].volume = cur_audio_cfg.system_audio_volume;
            sources[1].volume = cur_audio_cfg.system_audio2_volume;
            sources[2].volume = cur_audio_cfg.mic_volume;
            sources[3].volume = cur_audio_cfg.mic2_volume;

            var sys_peak: f32 = 0.0;
            var mic_peak: f32 = 0.0;
            for (&sources) |*src| {
                if (!src.enabled) continue;
                var raw_count: u32 = 0;
                var src_sr: u32 = MIX_SAMPLE_RATE;
                if (src.proc_capture) |ph| {
                    raw_count = process_audio_read(ph, &src.buffer, @intCast(src.buffer.len), &src.peak);
                    src_sr = MIX_SAMPLE_RATE;
                    if (process_audio_is_lost(ph)) {
                        process_audio_close(ph);
                        src.proc_capture = null;
                        src.next_retry_ns = now_ns + std.time.ns_per_s;
                        log.warn("Per-process audio lost, scheduling reconnect", .{});
                    }
                } else if (src.capture) |*capture| {
                    raw_count = capture.readSamples(&src.buffer, &src.peak);
                    src_sr = capture.sample_rate;
                    if (capture.device_lost) {
                        capture.deinit();
                        src.capture = null;
                        src.next_retry_ns = now_ns + std.time.ns_per_s;
                        log.warn("WASAPI device invalidated, scheduling reconnect", .{});
                    }
                } else if (now_ns >= src.next_retry_ns) {
                    src.next_retry_ns = now_ns + std.time.ns_per_s;
                    if (src.use_proc_mode and src.proc_pid != 0) {
                        if (process_audio_open(src.proc_pid, src.proc_exclude)) |ph| {
                            src.proc_capture = ph;
                            src.resampler = .{};
                            log.info("Per-process audio reconnected for PID {d}", .{src.proc_pid});
                        }
                    } else {
                        const recap = if (src.is_mic)
                            wasapi.WasapiCapture.initCapture(src.device_index)
                        else
                            wasapi.WasapiCapture.initLoopback(src.device_index);
                        if (recap) |c| {
                            src.capture = c;
                            src.resampler = .{};
                            if (src.is_mic) {
                                src.dsp = audio_dsp.VoiceChain.init(@floatFromInt(c.sample_rate));
                                src.dsp.configureMicChainEx(
                                    @floatFromInt(c.sample_rate),
                                    cur_audio_cfg.mic_noise_suppression,
                                    cur_audio_cfg.mic_ns_mode,
                                    cur_audio_cfg.mic_ns_strength,
                                    cur_audio_cfg.mic_compressor,
                                    cur_audio_cfg.mic_comp_amount,
                                    cur_audio_cfg.mic_gain_db,
                                    src.volume,
                                );
                            } else {
                                src.sys_dsp = audio_dsp.SystemChain.init(@floatFromInt(c.sample_rate));
                                src.sys_dsp.configureSystemChain(
                                    @floatFromInt(c.sample_rate),
                                    cur_audio_cfg.sys_clarity_filter,
                                    cur_audio_cfg.sys_compressor,
                                    cur_audio_cfg.sys_comp_amount,
                                    cur_audio_cfg.sys_gain_db,
                                    src.volume,
                                );
                            }
                            log.info("WASAPI audio device reconnected ({d} Hz)", .{c.sample_rate});
                        } else |_| {}
                    }
                    continue;
                } else {
                    continue;
                }
                if (raw_count == 0) continue;
                did_read = true;

                if (src.is_mic) {
                    if (dsp_changed) {
                        src.dsp.configureMicChainEx(
                            @floatFromInt(src_sr),
                            cur_audio_cfg.mic_noise_suppression,
                            cur_audio_cfg.mic_ns_mode,
                            cur_audio_cfg.mic_ns_strength,
                            cur_audio_cfg.mic_compressor,
                            cur_audio_cfg.mic_comp_amount,
                            cur_audio_cfg.mic_gain_db,
                            src.volume,
                        );
                    }
                    src.dsp.processBuffer(src.buffer[0..raw_count], 2);
                } else {
                    if (dsp_changed) {
                        src.sys_dsp.configureSystemChain(
                            @floatFromInt(src_sr),
                            cur_audio_cfg.sys_clarity_filter,
                            cur_audio_cfg.sys_compressor,
                            cur_audio_cfg.sys_comp_amount,
                            cur_audio_cfg.sys_gain_db,
                            src.volume,
                        );
                    }
                    src.sys_dsp.processBuffer(src.buffer[0..raw_count], 2);
                }

                var out_samples: []f32 = undefined;
                if (src_sr != MIX_SAMPLE_RATE) {
                    const converted = src.resampler.process(
                        src.buffer[0..raw_count],
                        src_sr,
                        &src.resample_buffer,
                        MIX_SAMPLE_RATE,
                    );
                    out_samples = src.resample_buffer[0..converted];
                } else {
                    out_samples = src.buffer[0..raw_count];
                }

                src.fifo.write(out_samples);

                if (src.is_mic) {
                    if (src.peak > mic_peak) mic_peak = src.peak;
                } else {
                    if (src.peak > sys_peak) sys_peak = src.peak;
                }
            }

            const scaled_sys: u32 = @intFromFloat(@min(sys_peak, 1.0) * 10000.0);
            self.stats.audio_peak_system.store(scaled_sys, .monotonic);
            const scaled_mic: u32 = @intFromFloat(@min(mic_peak, 1.0) * 10000.0);
            self.stats.audio_peak_mic.store(scaled_mic, .monotonic);

            var max_count: usize = 0;
            var any_enabled = false;
            for (&sources) |*src| {
                if (!src.enabled) continue;
                any_enabled = true;
                if (src.fifo.count > max_count) max_count = src.fifo.count;
            }
            if (any_enabled and expected_frames > total_frames_written + AUDIO_GAP_FILL_FRAMES) {
                const deficit_floats: usize = @intCast(@min((expected_frames - total_frames_written) * 2, 8192));
                for (&sources) |*src| {
                    if (!src.enabled) continue;
                    if (src.fifo.count < deficit_floats) src.fifo.padZeros(deficit_floats - src.fifo.count);
                    if (src.fifo.count > max_count) max_count = src.fifo.count;
                }
            }
            for (&sources) |*src| {
                if (!src.enabled) continue;
                if (max_count > src.fifo.count + 1920) {
                    src.fifo.padZeros((max_count - src.fifo.count) & ~@as(usize, 1));
                }
            }

            var min_count: usize = if (max_count > 0) max_count else 0;
            for (&sources) |*src| {
                if (!src.enabled) continue;
                if (src.fifo.count < min_count) min_count = src.fifo.count;
            }

            while (min_count >= 2 and total_frames_written < max_allowed_frames) {
                const pair_count = @min(min_count, 2048) & ~@as(usize, 1);
                if (pair_count == 0) break;

                @memset(chunk_mix[0..pair_count], 0.0);
                @memset(chunk_sys[0..pair_count], 0.0);
                @memset(chunk_mic[0..pair_count], 0.0);
                var has_mic_src = false;
                var has_sys_src = false;
                for (&sources, 0..) |*src, src_idx| {
                    if (!src.enabled) continue;
                    _ = src.fifo.read(chunk_src[src_idx][0..pair_count]);
                    if (self.mux) |*m| {
                        if (src.track >= 0) {
                            m.writeAudioSamplesTrack(@intCast(src.track), chunk_src[src_idx][0..pair_count], 0) catch {};
                        }
                    }
                    if (src.is_mic) {
                        has_mic_src = true;
                        for (0..pair_count) |i| {
                            chunk_mic[i] += chunk_src[src_idx][i];
                            chunk_mix[i] += chunk_src[src_idx][i];
                        }
                    } else {
                        has_sys_src = true;
                        for (0..pair_count) |i| {
                            chunk_sys[i] += chunk_src[src_idx][i];
                            chunk_mix[i] += chunk_src[src_idx][i];
                        }
                    }
                }
                for (chunk_mix[0..pair_count]) |*s_ptr| {
                    s_ptr.* = std.math.clamp(s_ptr.*, -1.0, 1.0);
                }
                for (chunk_sys[0..pair_count]) |*s_ptr| {
                    s_ptr.* = std.math.clamp(s_ptr.*, -1.0, 1.0);
                }
                for (chunk_mic[0..pair_count]) |*s_ptr| {
                    s_ptr.* = std.math.clamp(s_ptr.*, -1.0, 1.0);
                }

                const split_mic_sys = (self.wav_out != null) and has_mic_src and has_sys_src;
                if (self.mux) |*m| {
                    if (split_mic_sys) {
                        m.writeAudioSamplesTrack(SOURCE_MIX_TRACK, chunk_mic[0..pair_count], 0) catch {};
                    } else {
                        m.writeAudioSamplesTrack(SOURCE_MIX_TRACK, chunk_mix[0..pair_count], 0) catch {};
                    }
                }
                if (self.stream_mux) |*sm| {
                    sm.writeAudioSamplesTrack(SOURCE_MIX_TRACK, chunk_mix[0..pair_count], 0) catch {};
                }
                if (self.wav_out) |*w| {
                    if (has_sys_src) {
                        w.writeSamplesFloat(chunk_sys[0..pair_count]);
                    } else {
                        w.writeSamplesFloat(chunk_mix[0..pair_count]);
                    }
                }
                total_frames_written += pair_count / 2;
                did_read = true;

                min_count = 2048;
                for (&sources) |*src| {
                    if (!src.enabled) continue;
                    if (src.fifo.count < min_count) min_count = src.fifo.count;
                }
            }

            if (total_frames_written >= max_allowed_frames) {
                for (&sources) |*src| {
                    if (!src.enabled) continue;
                    if (src.fifo.count > AUDIO_BACKLOG_TRIM_FLOATS) {
                        src.fifo.discard(src.fifo.count - AUDIO_BACKLOG_KEEP_FLOATS);
                    }
                }
            }

            if (!any_enabled and expected_frames > total_frames_written + AUDIO_GAP_FILL_FRAMES) {
                const diff_frames = expected_frames - total_frames_written;
                const chunk_frames: usize = @intCast(@min(diff_frames, 960));
                const float_count: usize = chunk_frames * 2;
                @memset(chunk_mix[0..float_count], 0.0);
                if (self.mux) |*m| {
                    m.writeAudioSamplesTrack(SOURCE_MIX_TRACK, chunk_mix[0..float_count], 0) catch {};
                    for (&sources) |*src| {
                        if (src.enabled and src.track >= 0) {
                            m.writeAudioSamplesTrack(@intCast(src.track), chunk_mix[0..float_count], 0) catch {};
                        }
                    }
                }
                if (self.wav_out) |*w| w.writeSamplesFloat(chunk_mix[0..float_count]);
                total_frames_written += chunk_frames;
                did_read = true;
            }

            if (!did_read) {
                clock.sleepMs(5);
            } else {
                clock.sleepMs(3);
            }
        }
    }
};
