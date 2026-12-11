//! DXGI Desktop Duplication capture backend for Windows (Windows 8, 10, 11).
//! Direct Zero-Copy capture pipeline: frames stay in GPU VRAM (D3D11Texture2D).
const std = @import("std");
pub const d3d11 = @import("d3d11_utils.zig");
const types = @import("../../core/types.zig");

pub const HRESULT = i32;
pub const S_OK = 0;

pub const DXGI_OUTDUPL_FRAME_INFO = extern struct {
    LastPresentTime: i64,
    LastMouseUpdateTime: i64,
    AccumulatedFrames: u32,
    RectsCoalesced: i32,
    ProtectedContentMaskedOut: i32,
    PointerPosition: extern struct {
        Position: extern struct { x: i32, y: i32 },
        Visible: i32,
    },
    TotalMetadataBufferSize: u32,
    PointerShapeBufferSize: u32,
};

pub const DXGI_OUTPUT_DESC = extern struct {
    DeviceName: [32]u16,
    DesktopCoordinates: extern struct {
        left: i32,
        top: i32,
        right: i32,
        bottom: i32,
    },
    AttachedToDesktop: i32,
    Rotation: u32,
    Monitor: ?*anyopaque,
};

// COM GUIDs
const IID_IDXGIFactory1 = std.os.windows.GUID{
    .Data1 = 0x770aae78,
    .Data2 = 0xf26f,
    .Data3 = 0x4dba,
    .Data4 = .{ 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 },
};

const IID_IDXGIOutput1 = std.os.windows.GUID{
    .Data1 = 0x00cddea8,
    .Data2 = 0x939b,
    .Data3 = 0x4b83,
    .Data4 = .{ 0xa3, 0x40, 0xa6, 0x85, 0x22, 0x66, 0x66, 0xcc },
};

const IID_ID3D11Texture2D = std.os.windows.GUID{
    .Data1 = 0x6f15aaf2,
    .Data2 = 0xd208,
    .Data3 = 0x4e89,
    .Data4 = .{ 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c },
};

const IID_IDXGISurface1 = std.os.windows.GUID{
    .Data1 = 0x4AE63092,
    .Data2 = 0x6327,
    .Data3 = 0x4829,
    .Data4 = .{ 0x88, 0x2C, 0x2E, 0x6A, 0x83, 0xFD, 0x5D, 0x3E },
};

pub const IDXGISurface1 = extern struct {
    vtable: *const VTable,
    pub const VTable = extern struct {
        // IUnknown (3)
        base: d3d11.IUnknown.VTable,
        // IDXGIObject (4)
        SetPrivateData: ?*const anyopaque,
        SetPrivateDataInterface: ?*const anyopaque,
        GetPrivateData: ?*const anyopaque,
        GetParent: ?*const anyopaque,
        // IDXGIDeviceSubObject (1)
        GetDevice: ?*const anyopaque,
        // IDXGISurface (3)
        GetDesc: ?*const anyopaque,
        Map: ?*const anyopaque,
        Unmap: ?*const anyopaque,
        // IDXGISurface1 (2)
        GetDC: *const fn (self: *IDXGISurface1, Discard: i32, phdc: *?*anyopaque) callconv(.winapi) HRESULT,
        ReleaseDC: *const fn (self: *IDXGISurface1, pDirtyRect: ?*anyopaque) callconv(.winapi) HRESULT,
    };

    pub inline fn release(self: *IDXGISurface1) u32 {
        return self.vtable.base.Release(@ptrCast(self));
    }
};

pub const CURSORINFO = extern struct {
    cbSize: u32 = @sizeOf(CURSORINFO),
    flags: u32 = 0,
    hCursor: ?*anyopaque = null,
    ptScreenPos: extern struct { x: i32, y: i32 } = .{ .x = 0, .y = 0 },
};

pub const ICONINFO = extern struct {
    fIcon: i32 = 0,
    xHotspot: u32 = 0,
    yHotspot: u32 = 0,
    hbmMask: ?*anyopaque = null,
    hbmColor: ?*anyopaque = null,
};

pub extern "user32" fn GetCursorInfo(pci: *CURSORINFO) callconv(.winapi) i32;
pub extern "user32" fn GetIconInfo(hIcon: ?*anyopaque, piconinfo: *ICONINFO) callconv(.winapi) i32;
pub extern "gdi32" fn DeleteObject(ho: ?*anyopaque) callconv(.winapi) i32;
pub extern "user32" fn DrawIconEx(
    hdc: ?*anyopaque,
    xLeft: i32,
    yTop: i32,
    hIcon: ?*anyopaque,
    cxWidth: i32,
    cyWidth: i32,
    istepIfAniCur: u32,
    hbrFlickerFreeDraw: ?*anyopaque,
    diFlags: u32,
) callconv(.winapi) i32;

pub const IDXGIOutputDuplication = extern struct {
    vtable: *const VTable,

    pub const VTable = extern struct {
        // IUnknown (3)
        base: d3d11.IUnknown.VTable,
        // IDXGIObject (4)
        SetPrivateData: ?*const anyopaque,
        SetPrivateDataInterface: ?*const anyopaque,
        GetPrivateData: ?*const anyopaque,
        GetParent: ?*const anyopaque,
        // IDXGIOutputDuplication (8)
        GetDesc: ?*const anyopaque,
        AcquireNextFrame: *const fn (
            self: *IDXGIOutputDuplication,
            TimeoutInMilliseconds: u32,
            pFrameInfo: *DXGI_OUTDUPL_FRAME_INFO,
            ppDesktopResource: *?*d3d11.ID3D11Resource,
        ) callconv(.winapi) HRESULT,
        GetFrameDirtyRects: ?*const anyopaque,
        GetFrameMoveRects: ?*const anyopaque,
        GetFramePointerShape: ?*const anyopaque,
        MapDesktopSurface: ?*const anyopaque,
        UnMapDesktopSurface: ?*const anyopaque,
        ReleaseFrame: *const fn (self: *IDXGIOutputDuplication) callconv(.winapi) HRESULT,
    };

    pub inline fn release(self: *IDXGIOutputDuplication) u32 {
        return self.vtable.base.Release(@ptrCast(self));
    }
};

pub const IDXGIOutput = extern struct {
    vtable: *const VTable,

    pub const VTable = extern struct {
        // IUnknown (3)
        base: d3d11.IUnknown.VTable,
        // IDXGIObject (4)
        SetPrivateData: ?*const anyopaque,
        SetPrivateDataInterface: ?*const anyopaque,
        GetPrivateData: ?*const anyopaque,
        GetParent: ?*const anyopaque,
        // IDXGIOutput (12)
        GetDesc: *const fn (self: *IDXGIOutput, pDesc: *DXGI_OUTPUT_DESC) callconv(.winapi) HRESULT,
        GetDisplayModeList: ?*const anyopaque,
        FindClosestMatchingMode: ?*const anyopaque,
        WaitForVBlank: ?*const anyopaque,
        TakeOwnership: ?*const anyopaque,
        ReleaseOwnership: ?*const anyopaque,
        GetGammaControlCapabilities: ?*const anyopaque,
        SetGammaControl: ?*const anyopaque,
        GetGammaControl: ?*const anyopaque,
        SetDisplaySurface: ?*const anyopaque,
        GetDisplaySurfaceData: ?*const anyopaque,
        GetFrameStatistics: ?*const anyopaque,
    };

    pub inline fn release(self: *IDXGIOutput) u32 {
        return self.vtable.base.Release(@ptrCast(self));
    }
};

pub const IDXGIOutput1 = extern struct {
    vtable: *const VTable,

    pub const VTable = extern struct {
        // IUnknown (3)
        base: d3d11.IUnknown.VTable,
        // IDXGIObject (4)
        SetPrivateData: ?*const anyopaque,
        SetPrivateDataInterface: ?*const anyopaque,
        GetPrivateData: ?*const anyopaque,
        GetParent: ?*const anyopaque,
        // IDXGIOutput (12)
        GetDesc: ?*const anyopaque,
        GetDisplayModeList: ?*const anyopaque,
        FindClosestMatchingMode: ?*const anyopaque,
        WaitForVBlank: ?*const anyopaque,
        TakeOwnership: ?*const anyopaque,
        ReleaseOwnership: ?*const anyopaque,
        GetGammaControlCapabilities: ?*const anyopaque,
        SetGammaControl: ?*const anyopaque,
        GetGammaControl: ?*const anyopaque,
        SetDisplaySurface: ?*const anyopaque,
        GetDisplaySurfaceData: ?*const anyopaque,
        GetFrameStatistics: ?*const anyopaque,
        // IDXGIOutput1 (4)
        GetDisplayModeList1: ?*const anyopaque,
        FindClosestMatchingMode1: ?*const anyopaque,
        GetDisplaySurfaceData1: ?*const anyopaque,
        DuplicateOutput: *const fn (
            self: *IDXGIOutput1,
            pDevice: *d3d11.IUnknown,
            ppOutputDuplication: *?*IDXGIOutputDuplication,
        ) callconv(.winapi) HRESULT,
    };

    pub inline fn release(self: *IDXGIOutput1) u32 {
        return self.vtable.base.Release(@ptrCast(self));
    }
};

pub const IID_IDXGIOutput5 = std.os.windows.GUID{
    .Data1 = 0x80a07424,
    .Data2 = 0xab52,
    .Data3 = 0x42eb,
    .Data4 = .{ 0x83, 0x3c, 0x0c, 0x42, 0xfd, 0x28, 0x2d, 0x98 },
};

pub const IDXGIOutput5 = extern struct {
    vtable: *const VTable,

    pub const VTable = extern struct {
        // IUnknown (3)
        base: d3d11.IUnknown.VTable,
        // IDXGIObject (4)
        SetPrivateData: ?*const anyopaque,
        SetPrivateDataInterface: ?*const anyopaque,
        GetPrivateData: ?*const anyopaque,
        GetParent: ?*const anyopaque,
        // IDXGIOutput (12)
        GetDesc: ?*const anyopaque,
        GetDisplayModeList: ?*const anyopaque,
        FindClosestMatchingMode: ?*const anyopaque,
        WaitForVBlank: ?*const anyopaque,
        TakeOwnership: ?*const anyopaque,
        ReleaseOwnership: ?*const anyopaque,
        GetGammaControlCapabilities: ?*const anyopaque,
        SetGammaControl: ?*const anyopaque,
        GetGammaControl: ?*const anyopaque,
        SetDisplaySurface: ?*const anyopaque,
        GetDisplaySurfaceData: ?*const anyopaque,
        GetFrameStatistics: ?*const anyopaque,
        // IDXGIOutput1 (4)
        GetDisplayModeList1: ?*const anyopaque,
        FindClosestMatchingMode1: ?*const anyopaque,
        GetDisplaySurfaceData1: ?*const anyopaque,
        DuplicateOutput: ?*const anyopaque,
        // IDXGIOutput2 (1)
        SupportsOverlays: ?*const anyopaque,
        // IDXGIOutput3 (1)
        CheckOverlaySupport: ?*const anyopaque,
        // IDXGIOutput4 (1)
        CheckOverlayColorSpaceSupport: ?*const anyopaque,
        // IDXGIOutput5 (1)
        DuplicateOutput1: *const fn (
            self: *IDXGIOutput5,
            pDevice: *d3d11.IUnknown,
            Flags: u32,
            SupportedFormatsCount: u32,
            pSupportedFormats: [*]const u32,
            ppOutputDuplication: *?*IDXGIOutputDuplication,
        ) callconv(.winapi) HRESULT,
    };

    pub inline fn release(self: *IDXGIOutput5) u32 {
        return self.vtable.base.Release(@ptrCast(self));
    }
};

pub const DXGI_ADAPTER_DESC1 = extern struct {
    Description: [128]u16,
    VendorId: u32,
    DeviceId: u32,
    SubSysId: u32,
    Revision: u32,
    DedicatedVideoMemory: usize,
    DedicatedSystemMemory: usize,
    SharedSystemMemory: usize,
    AdapterLuid: extern struct { LowPart: u32, HighPart: i32 },
    Flags: u32,
};

pub const IDXGIAdapter1 = extern struct {
    vtable: *const VTable,

    pub const VTable = extern struct {
        // IUnknown (3)
        base: d3d11.IUnknown.VTable,
        // IDXGIObject (4)
        SetPrivateData: ?*const anyopaque,
        SetPrivateDataInterface: ?*const anyopaque,
        GetPrivateData: ?*const anyopaque,
        GetParent: ?*const anyopaque,
        // IDXGIAdapter (3)
        EnumOutputs: *const fn (self: *IDXGIAdapter1, Output: u32, ppOutput: *?*IDXGIOutput) callconv(.winapi) HRESULT,
        GetDesc: ?*const anyopaque,
        CheckInterfaceSupport: ?*const anyopaque,
        // IDXGIAdapter1 (1)
        GetDesc1: *const fn (self: *IDXGIAdapter1, pDesc: *DXGI_ADAPTER_DESC1) callconv(.winapi) HRESULT,
    };

    pub inline fn release(self: *IDXGIAdapter1) u32 {
        return self.vtable.base.Release(@ptrCast(self));
    }
};

pub const IDXGIFactory1 = extern struct {
    vtable: *const VTable,

    pub const VTable = extern struct {
        // IUnknown (3)
        base: d3d11.IUnknown.VTable,
        // IDXGIObject (4)
        SetPrivateData: ?*const anyopaque,
        SetPrivateDataInterface: ?*const anyopaque,
        GetPrivateData: ?*const anyopaque,
        GetParent: ?*const anyopaque,
        // IDXGIFactory (5)
        EnumAdapters: ?*const anyopaque,
        MakeWindowAssociation: ?*const anyopaque,
        GetWindowAssociation: ?*const anyopaque,
        CreateSwapChain: ?*const anyopaque,
        CreateSoftwareAdapter: ?*const anyopaque,
        // IDXGIFactory1 (2)
        EnumAdapters1: *const fn (self: *IDXGIFactory1, Adapter: u32, ppAdapter: *?*IDXGIAdapter1) callconv(.winapi) HRESULT,
        IsCurrent: ?*const anyopaque,
    };

    pub inline fn release(self: *IDXGIFactory1) u32 {
        return self.vtable.base.Release(@ptrCast(self));
    }
};

pub extern "dxgi" fn CreateDXGIFactory1(riid: *const std.os.windows.GUID, ppFactory: *?*IDXGIFactory1) callconv(.winapi) HRESULT;
pub extern "user32" fn OpenInputDesktop(dwFlags: u32, fInherit: i32, dwDesiredAccess: u32) callconv(.winapi) ?*anyopaque;
pub extern "user32" fn SetThreadDesktop(hDesktop: ?*anyopaque) callconv(.winapi) i32;
pub extern "user32" fn CloseDesktop(hDesktop: ?*anyopaque) callconv(.winapi) i32;
extern "kernel32" fn GetTickCount() callconv(.winapi) u32;

const DXGI_ERROR_ACCESS_LOST: HRESULT = @bitCast(@as(u32, 0x887A0026));
const DXGI_ERROR_INVALID_CALL: HRESULT = @bitCast(@as(u32, 0x887A0001));
const DXGI_ERROR_DEVICE_REMOVED: HRESULT = @bitCast(@as(u32, 0x887A0005));
const DXGI_ERROR_DEVICE_RESET: HRESULT = @bitCast(@as(u32, 0x887A0007));

fn getAdapterName(adapter: *IDXGIAdapter1, buf: *[128]u8) []const u8 {
    var desc: DXGI_ADAPTER_DESC1 = undefined;
    if (adapter.vtable.GetDesc1(adapter, &desc) != S_OK) return "Unknown Adapter";
    var len: usize = 0;
    for (desc.Description) |c| {
        if (c == 0 or len >= buf.len) break;
        buf[len] = if (c < 128) @intCast(c) else '?';
        len += 1;
    }
    return buf[0..len];
}

pub const DxgiCapture = struct {
    d3d: d3d11.D3D11Context,
    duplication: ?*IDXGIOutputDuplication,
    dest_textures: [6]*d3d11.ID3D11Texture2D,
    tex_index: usize = 0,
    desktop_handle: ?*anyopaque = null,
    width: u32,
    height: u32,
    monitor_index: u32,
    offset_x: i32 = 0,
    offset_y: i32 = 0,
    capture_cursor: bool = true,
    last_recreate_ms: u32 = 0,
    frame_count: u64 = 0,

    pub fn init(monitor_index: u32, capture_cursor: bool) !DxgiCapture {
        // Switch thread to active interactive input desktop (required when running via IDE / services / background tasks)
        const input_desk = OpenInputDesktop(0, 0, 0x10000000);
        if (input_desk) |desk| {
            _ = SetThreadDesktop(desk);
        }

        var factory: ?*IDXGIFactory1 = null;
        if (CreateDXGIFactory1(&IID_IDXGIFactory1, &factory) != S_OK or factory == null) {
            return error.DXGIFactoryCreationFailed;
        }
        defer _ = factory.?.release();

        var name_buf: [128]u8 = undefined;

        // Iterate through all adapters and outputs to find matching global monitor index
        var global_mon_idx: u32 = 0;
        var a_idx: u32 = 0;
        var curr_adapter: ?*IDXGIAdapter1 = null;
        while (factory.?.vtable.EnumAdapters1(factory.?, a_idx, &curr_adapter) == S_OK) : (a_idx += 1) {
            defer {
                if (curr_adapter) |a| _ = a.release();
                curr_adapter = null;
            }

            const adapter = curr_adapter.?;
            const adapter_name = getAdapterName(adapter, &name_buf);

            var o_idx: u32 = 0;
            var curr_output: ?*IDXGIOutput = null;
            while (adapter.vtable.EnumOutputs(adapter, o_idx, &curr_output) == S_OK) : (o_idx += 1) {
                defer {
                    if (curr_output) |o| _ = o.release();
                    curr_output = null;
                }

                if (global_mon_idx != monitor_index) {
                    global_mon_idx += 1;
                    continue;
                }
                global_mon_idx += 1;

                std.log.scoped(.dxgi).info("Checking Adapter [{d}]: '{s}', Output [{d}]", .{ a_idx, adapter_name, o_idx });

                const output = curr_output.?;
                var desc: DXGI_OUTPUT_DESC = undefined;
                _ = output.vtable.GetDesc(output, &desc);
                const width: u32 = @intCast(desc.DesktopCoordinates.right - desc.DesktopCoordinates.left);
                const height: u32 = @intCast(desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top);
                std.log.scoped(.dxgi).info("  -> Found Monitor [{d}]: {d}x{d}", .{ monitor_index, width, height });

                // Create D3D11 device bound to this adapter
                var d3d_ctx = d3d11.D3D11Context.initWithAdapter(@ptrCast(adapter)) catch |err| {
                    std.log.scoped(.dxgi).warn("  -> Failed to create D3D11 device on adapter: {s}", .{@errorName(err)});
                    continue;
                };

                var duplication: ?*IDXGIOutputDuplication = null;

                // Modern 2026 Path: Try IDXGIOutput5::DuplicateOutput1 for HDR10 (BT.2020 10-bit) & WCG displays
                var output5_ptr: ?*anyopaque = null;
                if (output.vtable.base.QueryInterface(@ptrCast(output), &IID_IDXGIOutput5, &output5_ptr) == S_OK and output5_ptr != null) {
                    const output5: *IDXGIOutput5 = @ptrCast(@alignCast(output5_ptr.?));
                    defer _ = output5.release();
                    const supported_formats = [_]u32{
                        d3d11.DXGI_FORMAT_B8G8R8A8_UNORM,
                        24, // DXGI_FORMAT_R10G10B10A2_UNORM (10-bit HDR)
                        10, // DXGI_FORMAT_R16G16B16A16_FLOAT
                    };
                    const hr5 = output5.vtable.DuplicateOutput1(output5, @ptrCast(d3d_ctx.device), 0, supported_formats.len, &supported_formats, &duplication);
                    if (hr5 == S_OK and duplication != null) {
                        std.log.scoped(.dxgi).info("  -> DuplicateOutput1 (DXGI 1.5 HDR / WCG) activated on adapter '{s}'!", .{adapter_name});
                    }
                }

                if (duplication == null) {
                    var output1_ptr: ?*anyopaque = null;
                    if (output.vtable.base.QueryInterface(@ptrCast(output), &IID_IDXGIOutput1, &output1_ptr) != S_OK or output1_ptr == null) {
                        d3d_ctx.deinit();
                        continue;
                    }
                    const output1: *IDXGIOutput1 = @ptrCast(@alignCast(output1_ptr.?));
                    defer _ = output1.release();

                    const hr = output1.vtable.DuplicateOutput(output1, @ptrCast(d3d_ctx.device), &duplication);
                    if (hr != S_OK or duplication == null) {
                        std.log.scoped(.dxgi).warn("  -> DuplicateOutput returned HRESULT=0x{x} on adapter '{s}'", .{
                            @as(u32, @bitCast(hr)),
                            adapter_name,
                        });
                        d3d_ctx.deinit();
                        continue;
                    }
                }

                std.log.scoped(.dxgi).info("  -> DuplicateOutput SUCCEEDED on adapter '{s}'!", .{adapter_name});

                const tex_desc = d3d11.D3D11_TEXTURE2D_DESC{
                    .Width = width,
                    .Height = height,
                    .Format = d3d11.DXGI_FORMAT_B8G8R8A8_UNORM,
                    .Usage = d3d11.D3D11_USAGE_DEFAULT,
                    .BindFlags = d3d11.D3D11_BIND_RENDER_TARGET | d3d11.D3D11_BIND_SHADER_RESOURCE,
                    .MiscFlags = 0,
                };

                var dest_texs: [6]*d3d11.ID3D11Texture2D = undefined;
                var created_cnt: usize = 0;
                errdefer for (0..created_cnt) |i| {
                    _ = dest_texs[i].release();
                };
                for (0..6) |i| {
                    dest_texs[i] = d3d_ctx.device.createTexture2D(&tex_desc) catch |err| {
                        for (0..created_cnt) |j| {
                            _ = dest_texs[j].release();
                        }
                        _ = duplication.?.release();
                        d3d_ctx.deinit();
                        return err;
                    };
                    created_cnt += 1;
                }

                return .{
                    .d3d = d3d_ctx,
                    .duplication = duplication.?,
                    .dest_textures = dest_texs,
                    .desktop_handle = input_desk,
                    .width = width,
                    .height = height,
                    .offset_x = desc.DesktopCoordinates.left,
                    .offset_y = desc.DesktopCoordinates.top,
                    .monitor_index = monitor_index,
                    .capture_cursor = capture_cursor,
                };
            }
        }

        if (input_desk) |desk| {
            _ = CloseDesktop(desk);
        }

        return error.DXGIOutputNotFound;
    }

    fn drawCursor(self: *DxgiCapture) void {
        var ci = CURSORINFO{};
        if (GetCursorInfo(&ci) == 0) return;
        if ((ci.flags & 1) == 0 or ci.hCursor == null) return; // 1 = CURSOR_SHOWING

        var surf_ptr: ?*anyopaque = null;
        const cur_tex = self.dest_textures[self.tex_index];
        if (cur_tex.vtable.base.base.QueryInterface(@ptrCast(cur_tex), &IID_IDXGISurface1, &surf_ptr) != S_OK or surf_ptr == null) {
            return;
        }
        const surf: *IDXGISurface1 = @ptrCast(@alignCast(surf_ptr.?));
        defer _ = surf.vtable.base.Release(@ptrCast(surf));

        var hdc: ?*anyopaque = null;
        if (surf.vtable.GetDC(surf, 0, &hdc) != S_OK or hdc == null) return;
        defer _ = surf.vtable.ReleaseDC(surf, null);

        var cursor_x = ci.ptScreenPos.x - self.offset_x;
        var cursor_y = ci.ptScreenPos.y - self.offset_y;

        var ii = ICONINFO{};
        if (GetIconInfo(ci.hCursor, &ii) != 0) {
            cursor_x -= @intCast(ii.xHotspot);
            cursor_y -= @intCast(ii.yHotspot);
            if (ii.hbmMask) |m| _ = DeleteObject(m);
            if (ii.hbmColor) |c| _ = DeleteObject(c);
        }

        _ = DrawIconEx(hdc, cursor_x, cursor_y, ci.hCursor, 0, 0, 0, null, 0x0003); // DI_NORMAL
    }

    fn recreateDuplication(self: *DxgiCapture) bool {
        const now_ms = GetTickCount();
        if (self.last_recreate_ms != 0 and now_ms -% self.last_recreate_ms < 500) {
            return false;
        }
        self.last_recreate_ms = now_ms;

        if (self.duplication) |dup| {
            _ = dup.release();
            self.duplication = null;
        }

        const new_desk = OpenInputDesktop(0, 0, 0x01FF);
        if (new_desk) |desk| {
            _ = SetThreadDesktop(desk);
            if (self.desktop_handle) |old_desk| {
                _ = CloseDesktop(old_desk);
            }
            self.desktop_handle = desk;
        }

        var factory: ?*IDXGIFactory1 = null;
        if (CreateDXGIFactory1(&IID_IDXGIFactory1, &factory) != S_OK or factory == null) {
            return false;
        }
        defer _ = factory.?.release();

        var global_mon_idx: u32 = 0;
        var a_idx: u32 = 0;
        var curr_adapter: ?*IDXGIAdapter1 = null;
        while (factory.?.vtable.EnumAdapters1(factory.?, a_idx, &curr_adapter) == S_OK) : (a_idx += 1) {
            defer {
                if (curr_adapter) |a| _ = a.release();
                curr_adapter = null;
            }
            const adapter = curr_adapter.?;
            var o_idx: u32 = 0;
            var curr_output: ?*IDXGIOutput = null;
            while (adapter.vtable.EnumOutputs(adapter, o_idx, &curr_output) == S_OK) : (o_idx += 1) {
                defer {
                    if (curr_output) |o| _ = o.release();
                    curr_output = null;
                }
                if (global_mon_idx != self.monitor_index) {
                    global_mon_idx += 1;
                    continue;
                }
                const output = curr_output.?;
                var desc: DXGI_OUTPUT_DESC = undefined;
                _ = output.vtable.GetDesc(output, &desc);
                const new_w_i = desc.DesktopCoordinates.right - desc.DesktopCoordinates.left;
                const new_h_i = desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top;
                if (new_w_i <= 0 or new_h_i <= 0) return false;
                const new_w: u32 = @intCast(new_w_i);
                const new_h: u32 = @intCast(new_h_i);

                var dup_new: ?*IDXGIOutputDuplication = null;
                var output5_ptr: ?*anyopaque = null;
                if (output.vtable.base.QueryInterface(@ptrCast(output), &IID_IDXGIOutput5, &output5_ptr) == S_OK and output5_ptr != null) {
                    const output5: *IDXGIOutput5 = @ptrCast(@alignCast(output5_ptr.?));
                    defer _ = output5.release();
                    const supported_formats = [_]u32{
                        d3d11.DXGI_FORMAT_B8G8R8A8_UNORM,
                        24,
                        10,
                    };
                    _ = output5.vtable.DuplicateOutput1(output5, @ptrCast(self.d3d.device), 0, supported_formats.len, &supported_formats, &dup_new);
                }
                if (dup_new == null) {
                    var output1_ptr: ?*anyopaque = null;
                    if (output.vtable.base.QueryInterface(@ptrCast(output), &IID_IDXGIOutput1, &output1_ptr) == S_OK and output1_ptr != null) {
                        const output1: *IDXGIOutput1 = @ptrCast(@alignCast(output1_ptr.?));
                        defer _ = output1.release();
                        _ = output1.vtable.DuplicateOutput(output1, @ptrCast(self.d3d.device), &dup_new);
                    }
                }
                if (dup_new) |d| {
                    if (new_w != self.width or new_h != self.height) {
                        const tex_desc = d3d11.D3D11_TEXTURE2D_DESC{
                            .Width = new_w,
                            .Height = new_h,
                            .Format = d3d11.DXGI_FORMAT_B8G8R8A8_UNORM,
                            .Usage = d3d11.D3D11_USAGE_DEFAULT,
                            .BindFlags = d3d11.D3D11_BIND_RENDER_TARGET | d3d11.D3D11_BIND_SHADER_RESOURCE,
                            .MiscFlags = 0,
                        };
                        var new_texs: [6]*d3d11.ID3D11Texture2D = undefined;
                        var ok: usize = 0;
                        for (0..6) |i| {
                            new_texs[i] = self.d3d.device.createTexture2D(&tex_desc) catch {
                                for (0..ok) |j| _ = new_texs[j].release();
                                _ = d.release();
                                return false;
                            };
                            ok += 1;
                        }
                        for (self.dest_textures) |old_t| _ = old_t.release();
                        self.dest_textures = new_texs;
                        self.width = new_w;
                        self.height = new_h;
                    }
                    self.offset_x = desc.DesktopCoordinates.left;
                    self.offset_y = desc.DesktopCoordinates.top;
                    self.duplication = d;
                    std.log.scoped(.dxgi).info("DXGI duplication recovered ({d}x{d})", .{ self.width, self.height });
                    return true;
                }
                return false;
            }
        }
        return false;
    }

    pub fn acquireFrame(self: *DxgiCapture, timeout_ms: u32, pts_nanos: u64) !?types.VideoFrame {
        if (self.duplication == null) {
            if (!self.recreateDuplication()) return null;
        }
        const dup = self.duplication orelse return null;

        var frame_info: DXGI_OUTDUPL_FRAME_INFO = undefined;
        var resource: ?*d3d11.ID3D11Resource = null;

        const hr = dup.vtable.AcquireNextFrame(dup, timeout_ms, &frame_info, &resource);
        if (hr == d3d11.DXGI_ERROR_WAIT_TIMEOUT) {
            return null;
        }
        if (hr == DXGI_ERROR_ACCESS_LOST or hr == DXGI_ERROR_INVALID_CALL or hr == DXGI_ERROR_DEVICE_REMOVED or hr == DXGI_ERROR_DEVICE_RESET) {
            _ = dup.release();
            self.duplication = null;
            _ = self.recreateDuplication();
            return null;
        }
        if (hr != S_OK or resource == null) {
            return error.AcquireNextFrameFailed;
        }
        defer {
            _ = resource.?.release();
            _ = dup.vtable.ReleaseFrame(dup);
        }

        var acquired_tex_ptr: ?*anyopaque = null;
        if (resource.?.vtable.base.QueryInterface(@ptrCast(resource.?), &IID_ID3D11Texture2D, &acquired_tex_ptr) != S_OK or acquired_tex_ptr == null) {
            return error.TextureInterfaceQueryFailed;
        }
        const acquired_tex: *d3d11.ID3D11Texture2D = @ptrCast(@alignCast(acquired_tex_ptr.?));
        defer _ = acquired_tex.release();

        const out_tex = self.dest_textures[self.tex_index];
        self.d3d.context.copyResource(@ptrCast(out_tex), @ptrCast(acquired_tex));
        self.tex_index = (self.tex_index + 1) % 6;

        self.frame_count += 1;
        return types.VideoFrame{
            .width = self.width,
            .height = self.height,
            .format = .bgra32,
            .pts_nanos = pts_nanos,
            .frame_index = self.frame_count,
            .gpu_texture_ptr = @ptrCast(out_tex),
        };
    }

    pub fn deinit(self: *DxgiCapture) void {
        for (self.dest_textures) |tex| {
            _ = tex.release();
        }
        if (self.duplication) |dup| {
            _ = dup.release();
            self.duplication = null;
        }
        self.d3d.deinit();
        if (self.desktop_handle) |desk| {
            _ = CloseDesktop(desk);
        }
    }
};
