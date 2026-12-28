#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmsystem.h>
#include <atomic>
#include <thread>
#include <mutex>
#include <vector>
#include <string>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <stdint.h>

#include "ffmpeg_bridge.h"
#include "imgui_bridge.h"
#include "wgc_bridge.h"
#include "process_audio.h"

extern "C" {
    uint32_t qneo_fast_screen_w(void);
    uint32_t qneo_fast_screen_h(void);
    uint64_t qneo_fast_bgra_to_i420(const uint8_t* bgra, uint32_t w, uint32_t h, uint8_t* out_i420, size_t out_cap);
    uint64_t qneo_fast_rle_encode(const uint8_t* in, size_t in_len, uint8_t* out, size_t out_cap);
    uint64_t qneo_fast_tile_delta_encode(const uint8_t* prev, const uint8_t* curr, uint32_t w, uint32_t h, uint32_t tile, uint8_t* out, size_t out_cap, uint32_t* out_dirty);
    int32_t qneo_fast_capture_bgra(uint8_t* out_bgra, uint32_t w, uint32_t h);
    int32_t qneo_transcode_file_to_mp4(const char* qpath, const char* mpath);
    int32_t qneo_transcode_file_to_mp4_ex(const char* qpath, const char* wav_path, const char* mpath);
}

static void write_wav_header_48k(FILE* wf, uint32_t sample_rate, uint32_t data_bytes) {
    uint8_t h[44];
    uint32_t riff = data_bytes + 36;
    uint32_t br = sample_rate * 4;
    uint16_t ba = 4;
    memcpy(h + 0, "RIFF", 4); memcpy(h + 4, &riff, 4);
    memcpy(h + 8, "WAVE", 4); memcpy(h + 12, "fmt ", 4);
    uint32_t s1 = 16; uint16_t pcm = 1, ch = 2, bps = 16;
    memcpy(h + 16, &s1, 4); memcpy(h + 20, &pcm, 2); memcpy(h + 22, &ch, 2);
    memcpy(h + 24, &sample_rate, 4); memcpy(h + 28, &br, 4);
    memcpy(h + 32, &ba, 2); memcpy(h + 34, &bps, 2);
    memcpy(h + 36, "data", 4); memcpy(h + 40, &data_bytes, 4);
    fseek(wf, 0, SEEK_SET);
    fwrite(h, 1, 44, wf);
}

struct MonitorEntry {
    HMONITOR hmon;
    uint32_t width;
    uint32_t height;
    std::string label;
};

struct WindowEntry {
    HWND hwnd;
    DWORD pid;
    std::string label;
};

struct AudioDevEntry {
    std::wstring id;
    std::string name;
};

static uint64_t qpc_now_ns() {
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
        if (freq.QuadPart == 0) return 0;
    }
    LARGE_INTEGER cnt;
    QueryPerformanceCounter(&cnt);
    return (uint64_t)(((double)cnt.QuadPart * 1000000000.0) / (double)freq.QuadPart);
}

template <typename T>
static inline T clamp_v(T v, T lo, T hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static std::string wide_to_utf8(const wchar_t* ws) {
    if (!ws || !*ws) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, &out[0], n, nullptr, nullptr);
    return out;
}

static BOOL CALLBACK enum_mon_cb(HMONITOR hmon, HDC, LPRECT rc, LPARAM lp) {
    auto* list = reinterpret_cast<std::vector<MonitorEntry>*>(lp);
    MONITORINFOEXW mi;
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(hmon, &mi);
    uint32_t w = (uint32_t)(rc->right - rc->left);
    uint32_t h = (uint32_t)(rc->bottom - rc->top);
    std::string name = wide_to_utf8(mi.szDevice);
    char buf[192];
    snprintf(buf, sizeof(buf), "[%zu] %s (%ux%u)", list->size(), name.c_str(), w, h);
    list->push_back({ hmon, w, h, buf });
    return TRUE;
}

static std::vector<MonitorEntry> list_monitors() {
    std::vector<MonitorEntry> out;
    EnumDisplayMonitors(nullptr, nullptr, enum_mon_cb, reinterpret_cast<LPARAM>(&out));
    return out;
}

static BOOL CALLBACK enum_win_cb(HWND hwnd, LPARAM lp) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    LONG ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return TRUE;
    wchar_t title[256];
    int len = GetWindowTextW(hwnd, title, 256);
    if (len <= 0) return TRUE;
    RECT rc;
    GetWindowRect(hwnd, &rc);
    if ((rc.right - rc.left) < 100 || (rc.bottom - rc.top) < 80) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    std::string proc_name = "app.exe";
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (hp) {
        wchar_t pbuf[MAX_PATH];
        DWORD psz = MAX_PATH;
        if (QueryFullProcessImageNameW(hp, 0, pbuf, &psz)) {
            std::string full = wide_to_utf8(pbuf);
            size_t slash = full.find_last_of("\\/");
            proc_name = (slash != std::string::npos) ? full.substr(slash + 1) : full;
        }
        CloseHandle(hp);
    }
    std::string t = wide_to_utf8(title);
    if (t.size() > 42) t.resize(42);
    char buf[256];
    snprintf(buf, sizeof(buf), "[%s] %s", proc_name.c_str(), t.c_str());
    reinterpret_cast<std::vector<WindowEntry>*>(lp)->push_back({ hwnd, pid, buf });
    return TRUE;
}

static std::vector<WindowEntry> list_windows() {
    std::vector<WindowEntry> out;
    EnumWindows(enum_win_cb, reinterpret_cast<LPARAM>(&out));
    return out;
}

static std::vector<AudioDevEntry> list_audio_devices(EDataFlow flow) {
    std::vector<AudioDevEntry> out;
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) {
        return out;
    }
    IMMDeviceCollection* col = nullptr;
    if (SUCCEEDED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col)) && col) {
        UINT cnt = 0;
        col->GetCount(&cnt);
        for (UINT i = 0; i < cnt; i++) {
            IMMDevice* dev = nullptr;
            if (SUCCEEDED(col->Item(i, &dev)) && dev) {
                LPWSTR id = nullptr;
                dev->GetId(&id);
                IPropertyStore* ps = nullptr;
                std::string friendly = "Audio Device";
                if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps)) && ps) {
                    PROPVARIANT pv;
                    PropVariantInit(&pv);
                    if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR) {
                        friendly = wide_to_utf8(pv.pwszVal);
                    }
                    PropVariantClear(&pv);
                    ps->Release();
                }
                if (id) {
                    out.push_back({ id, friendly });
                    CoTaskMemFree(id);
                }
                dev->Release();
            }
        }
        col->Release();
    }
    en->Release();
    return out;
}

struct DxgiCapture {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGIOutputDuplication* dup = nullptr;
    ID3D11Texture2D* frame_copy = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t monitor_idx = 0;
    bool ok = false;

    bool init(uint32_t mon_idx) {
        monitor_idx = mon_idx;
        IDXGIFactory1* fac = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac))) return false;
        IDXGIAdapter1* chosen_adapter = nullptr;
        IDXGIOutput* chosen_output = nullptr;
        uint32_t cur = 0;
        for (UINT ai = 0; ; ai++) {
            IDXGIAdapter1* ad = nullptr;
            if (fac->EnumAdapters1(ai, &ad) == DXGI_ERROR_NOT_FOUND) break;
            for (UINT oi = 0; ; oi++) {
                IDXGIOutput* out = nullptr;
                if (ad->EnumOutputs(oi, &out) == DXGI_ERROR_NOT_FOUND) break;
                if (cur == mon_idx) {
                    chosen_adapter = ad;
                    chosen_output = out;
                    break;
                }
                out->Release();
                cur++;
            }
            if (chosen_output) break;
            ad->Release();
        }
        if (!chosen_output) {
            fac->Release();
            return false;
        }
        D3D_FEATURE_LEVEL fl;
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        HRESULT hr = D3D11CreateDevice(chosen_adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, &device, &fl, &context);
        if (FAILED(hr)) {
            chosen_output->Release();
            chosen_adapter->Release();
            fac->Release();
            return false;
        }
        IDXGIOutput1* out1 = nullptr;
        hr = chosen_output->QueryInterface(__uuidof(IDXGIOutput1), (void**)&out1);
        if (SUCCEEDED(hr) && out1) {
            hr = out1->DuplicateOutput(device, &dup);
            out1->Release();
        }
        DXGI_OUTPUT_DESC od;
        chosen_output->GetDesc(&od);
        width = (uint32_t)(od.DesktopCoordinates.right - od.DesktopCoordinates.left);
        height = (uint32_t)(od.DesktopCoordinates.bottom - od.DesktopCoordinates.top);
        chosen_output->Release();
        chosen_adapter->Release();
        fac->Release();
        if (FAILED(hr) || !dup) {
            destroy();
            return false;
        }
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = width;
        td.Height = height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &frame_copy))) {
            destroy();
            return false;
        }
        ok = true;
        return true;
    }

    ID3D11Texture2D* acquire(uint32_t timeout_ms) {
        if (!ok || !dup) return nullptr;
        IDXGIResource* res = nullptr;
        DXGI_OUTDUPL_FRAME_INFO fi = {};
        HRESULT hr = dup->AcquireNextFrame(timeout_ms, &fi, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) return nullptr;
        if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) {
            uint32_t m = monitor_idx;
            destroy();
            init(m);
            return nullptr;
        }
        if (FAILED(hr)) return nullptr;
        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex) {
            context->CopyResource(frame_copy, tex);
            tex->Release();
        }
        res->Release();
        dup->ReleaseFrame();
        return frame_copy;
    }

    void destroy() {
        ok = false;
        if (frame_copy) { frame_copy->Release(); frame_copy = nullptr; }
        if (dup) { dup->Release(); dup = nullptr; }
        if (context) { context->Release(); context = nullptr; }
        if (device) { device->Release(); device = nullptr; }
    }
};

struct WasapiCap {
    IMMDevice* dev = nullptr;
    IAudioClient* client = nullptr;
    IAudioCaptureClient* cap = nullptr;
    WAVEFORMATEX* wf = nullptr;
    uint32_t sample_rate = 48000;
    uint16_t channels = 2;
    bool is_float = true;
    bool ok = false;

    bool init(EDataFlow flow, bool loopback, const std::wstring& dev_id) {
        IMMDeviceEnumerator* en = nullptr;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) return false;
        HRESULT hr = dev_id.empty()
            ? en->GetDefaultAudioEndpoint(flow, eConsole, &dev)
            : en->GetDevice(dev_id.c_str(), &dev);
        en->Release();
        if (FAILED(hr) || !dev) return false;
        if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client))) { destroy(); return false; }
        if (FAILED(client->GetMixFormat(&wf)) || !wf) { destroy(); return false; }
        sample_rate = wf->nSamplesPerSec;
        channels = wf->nChannels;
        is_float = (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
        if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
            auto* ex = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(wf);
            static const GUID KSDATAFORMAT_SUBTYPE_IEEE_FLOAT_L = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
            is_float = (memcmp(&ex->SubFormat, &KSDATAFORMAT_SUBTYPE_IEEE_FLOAT_L, sizeof(GUID)) == 0);
        }
        DWORD stream_flags = loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
        if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, stream_flags, 10000000, 0, wf, nullptr))) { destroy(); return false; }
        if (FAILED(client->GetService(__uuidof(IAudioCaptureClient), (void**)&cap))) { destroy(); return false; }
        if (FAILED(client->Start())) { destroy(); return false; }
        ok = true;
        return true;
    }

    uint32_t read_stereo_f32(float* out, uint32_t max_floats, float* out_peak, float gain) {
        if (!ok || !cap) return 0;
        uint32_t written = 0;
        float peak = 0.0f;
        UINT32 pkt_len = 0;
        HRESULT phr = cap->GetNextPacketSize(&pkt_len);
        if (phr == AUDCLNT_E_DEVICE_INVALIDATED || phr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
            destroy();
            return 0;
        }
        while (SUCCEEDED(phr) && pkt_len > 0) {
            if (written + 2 >= max_floats) break;
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            HRESULT ghr = cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (ghr == AUDCLNT_E_DEVICE_INVALIDATED || ghr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
                destroy();
                break;
            }
            if (FAILED(ghr)) break;
            uint32_t avail_frames = (max_floats - written) / 2;
            uint32_t take = std::min<uint32_t>(frames, avail_frames);
            for (UINT32 i = 0; i < take; i++) {
                float l = 0.0f, r = 0.0f;
                if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data) {
                    if (is_float) {
                        const float* fp = reinterpret_cast<const float*>(data);
                        l = fp[i * channels];
                        r = (channels > 1) ? fp[i * channels + 1] : l;
                    } else {
                        const int16_t* sp = reinterpret_cast<const int16_t*>(data);
                        l = sp[i * channels] / 32768.0f;
                        r = (channels > 1) ? (sp[i * channels + 1] / 32768.0f) : l;
                    }
                }
                l *= gain;
                r *= gain;
                float ap = std::max(std::fabs(l), std::fabs(r));
                if (ap > peak) peak = ap;
                out[written++] = clamp_v(l, -1.0f, 1.0f);
                out[written++] = clamp_v(r, -1.0f, 1.0f);
            }
            cap->ReleaseBuffer(frames);
            phr = cap->GetNextPacketSize(&pkt_len);
        }
        if (out_peak) *out_peak = std::min(peak, 1.0f);
        return written;
    }

    void destroy() {
        ok = false;
        if (client) { client->Stop(); }
        if (cap) { cap->Release(); cap = nullptr; }
        if (client) { client->Release(); client = nullptr; }
        if (wf) { CoTaskMemFree(wf); wf = nullptr; }
        if (dev) { dev->Release(); dev = nullptr; }
    }
};

struct BloodPipeline {
    std::atomic<bool> running{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> stream_live{false};
    std::atomic<uint64_t> captured_frames{0};
    std::atomic<uint64_t> encoded_frames{0};
    std::atomic<uint64_t> dropped_frames{0};
    std::atomic<uint64_t> file_bytes{0};
    std::atomic<uint64_t> duration_ns{0};
    std::atomic<float> sys_peak{0.0f};
    std::atomic<float> mic_peak{0.0f};

    std::thread cap_thread;
    std::thread aud_thread;
    std::mutex mux_mutex;
    std::atomic<bool> qneo_audio_done{true};
    std::atomic<bool> qneo_transcoding{false};
    bool qneo_mode = false;
    std::string qneo_file_path;
    std::string qneo_mp4_path;

    DxgiCapture dxgi;
    WgcCapture* wgc = nullptr;
    ID3D11Texture2D* wgc_tex = nullptr;
    VideoEncoderContext* enc = nullptr;
    MuxerContext* mux = nullptr;
    MuxerContext* stream_mux = nullptr;
    uint64_t start_ns = 0;

    static void on_packet(void* ud, const EncodedPacket* pkt) {
        auto* self = reinterpret_cast<BloodPipeline*>(ud);
        std::lock_guard<std::mutex> lk(self->mux_mutex);
        if (self->mux) {
            ffmpeg_muxer_write_video_packet(self->mux, pkt);
            self->file_bytes.fetch_add(pkt->size, std::memory_order_relaxed);
        }
        if (self->stream_mux) {
            if (ffmpeg_muxer_write_video_packet(self->stream_mux, pkt) < 0) {
                self->stream_live.store(false, std::memory_order_release);
            }
            if (!self->mux) {
                self->file_bytes.fetch_add(pkt->size, std::memory_order_relaxed);
            }
        }
        self->encoded_frames.fetch_add(1, std::memory_order_relaxed);
    }

    bool start(const UiState& st, const std::string& out_path, HWND target_hwnd, HMONITOR target_hmon) {
        if (running.load()) return false;
        captured_frames = 0;
        encoded_frames = 0;
        dropped_frames = 0;
        file_bytes = 0;
        duration_ns = 0;
        paused = false;
        stream_live = false;

        if (st.encoder_choice == 8) {
            qneo_mode = true;
            qneo_file_path = out_path + ".qneo";
            qneo_mp4_path = out_path + ".mp4";
            std::string qneo_wav_path = out_path + ".qneo.wav";
            uint32_t w = (qneo_fast_screen_w() + 1u) & ~1u;
            uint32_t h = (qneo_fast_screen_h() + 1u) & ~1u;
            uint32_t target_fps = (uint32_t)clamp_v(st.target_fps, 10, 60);
            bool rec_sys = st.record_system_audio;
            bool rec_mic = st.record_microphone;
            float sys_vol = st.system_volume;
            float mic_vol = st.mic_volume;

            timeBeginPeriod(1);
            start_ns = qpc_now_ns();
            qneo_audio_done.store(false, std::memory_order_release);
            qneo_transcoding.store(false, std::memory_order_release);
            running.store(true, std::memory_order_release);

            aud_thread = std::thread([this, qneo_wav_path, rec_sys, rec_mic, sys_vol, mic_vol]() {
                CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
                WasapiCap sys_cap, mic_cap;
                if (rec_sys) sys_cap.init(eRender, true, L"");
                if (rec_mic) mic_cap.init(eCapture, false, L"");
                uint32_t sr = sys_cap.ok ? sys_cap.sample_rate : (mic_cap.ok ? mic_cap.sample_rate : 48000);
                FILE* wf = fopen(qneo_wav_path.c_str(), "wb");
                if (!wf) {
                    sys_cap.destroy();
                    mic_cap.destroy();
                    qneo_audio_done.store(true, std::memory_order_release);
                    CoUninitialize();
                    return;
                }
                write_wav_header_48k(wf, sr, 0);
                uint32_t data_bytes = 0;
                uint64_t total_frames_out = 0;
                uint64_t aud_start_ns = qpc_now_ns();
                uint64_t next_reconnect_ns = aud_start_ns + 1000000000ULL;
                uint64_t paused_total_ns = 0;
                uint64_t pause_at_ns = 0;
                std::vector<float> sbuf(4096, 0.0f), mbuf(4096, 0.0f);
                std::vector<int16_t> pcm(4096, 0);
                std::vector<int16_t> zeros(1920, 0);
                while (running.load(std::memory_order_acquire)) {
                    if (paused.load(std::memory_order_relaxed)) {
                        if (pause_at_ns == 0) pause_at_ns = qpc_now_ns();
                        Sleep(5);
                        continue;
                    }
                    if (pause_at_ns != 0) {
                        uint64_t rn = qpc_now_ns();
                        if (rn > pause_at_ns) paused_total_ns += (rn - pause_at_ns);
                        pause_at_ns = 0;
                    }
                    uint64_t now_ns = qpc_now_ns();
                    if (now_ns >= next_reconnect_ns) {
                        next_reconnect_ns = now_ns + 1000000000ULL;
                        if (rec_sys && !sys_cap.ok) sys_cap.init(eRender, true, L"");
                        if (rec_mic && !mic_cap.ok) mic_cap.init(eCapture, false, L"");
                    }
                    float sp = 0.0f, mp = 0.0f;
                    uint32_t sn = sys_cap.ok ? sys_cap.read_stereo_f32(sbuf.data(), (uint32_t)sbuf.size(), &sp, sys_vol) : 0;
                    uint32_t mn = mic_cap.ok ? mic_cap.read_stereo_f32(mbuf.data(), (uint32_t)mbuf.size(), &mp, mic_vol) : 0;
                    sys_peak.store(sp, std::memory_order_relaxed);
                    mic_peak.store(mp, std::memory_order_relaxed);
                    uint32_t n = std::max(sn, mn);
                    if (n >= 2) {
                        for (uint32_t i = 0; i < n; i++) {
                            float v = ((i < sn) ? sbuf[i] : 0.0f) + ((i < mn) ? mbuf[i] : 0.0f);
                            v = clamp_v(v, -1.0f, 1.0f);
                            pcm[i] = (int16_t)(v * 32767.0f);
                        }
                        if (fwrite(pcm.data(), sizeof(int16_t), n, wf) == n) {
                            data_bytes += n * 2;
                            total_frames_out += n / 2;
                        }
                    } else {
                        uint64_t cur_ns = qpc_now_ns();
                        uint64_t base_ns = aud_start_ns + paused_total_ns;
                        uint64_t elapsed_ns = (cur_ns > base_ns) ? (cur_ns - base_ns) : 0;
                        uint64_t expected_frames = (elapsed_ns * sr) / 1000000000ULL;
                        if (expected_frames > total_frames_out + 960) {
                            uint64_t gap = std::min<uint64_t>(expected_frames - total_frames_out, 960);
                            if (fwrite(zeros.data(), sizeof(int16_t), (size_t)(gap * 2), wf) == (size_t)(gap * 2)) {
                                data_bytes += (uint32_t)(gap * 4);
                                total_frames_out += gap;
                            }
                        }
                        Sleep(4);
                    }
                }
                write_wav_header_48k(wf, sr, data_bytes);
                fflush(wf);
                fclose(wf);
                sys_cap.destroy();
                mic_cap.destroy();
                qneo_audio_done.store(true, std::memory_order_release);
                CoUninitialize();
            });

            cap_thread = std::thread([this, w, h, target_fps, qneo_wav_path, st]() {
                size_t bgra_sz = (size_t)w * h * 4;
                size_t y_sz = (size_t)w * h;
                size_t uv_sz = y_sz / 4;
                size_t i420_sz = y_sz + uv_sz * 2;
                size_t pkt_cap = i420_sz * 2 + 65536;
                std::vector<uint8_t> bgra(bgra_sz), i420(i420_sz);
                std::vector<uint8_t> prev_y(y_sz), prev_u(uv_sz), prev_v(uv_sz);
                std::vector<uint8_t> pkt_y(pkt_cap), pkt_u(uv_sz * 2 + 16384), pkt_v(uv_sz * 2 + 16384);

                DxgiCapture qdxgi;
                ID3D11Texture2D* staging = nullptr;
                bool use_dxgi = qdxgi.init((uint32_t)std::max(0, st.selected_monitor));
                if (use_dxgi && qdxgi.width == w && qdxgi.height == h) {
                    D3D11_TEXTURE2D_DESC sd = {};
                    sd.Width = w;
                    sd.Height = h;
                    sd.MipLevels = 1;
                    sd.ArraySize = 1;
                    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    sd.SampleDesc.Count = 1;
                    sd.Usage = D3D11_USAGE_STAGING;
                    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    if (FAILED(qdxgi.device->CreateTexture2D(&sd, nullptr, &staging))) {
                        use_dxgi = false;
                    }
                } else {
                    use_dxgi = false;
                }

                FILE* qf = fopen(qneo_file_path.c_str(), "wb");
                if (!qf) {
                    if (staging) staging->Release();
                    qdxgi.destroy();
                    running.store(false);
                    return;
                }
                setvbuf(qf, nullptr, _IOFBF, 1024 * 1024);

                uint8_t fhdr[24] = {0};
                fhdr[0] = 'Q'; fhdr[1] = 'N'; fhdr[2] = 'E'; fhdr[3] = 'F';
                *(uint32_t*)(fhdr + 4) = 3;
                *(uint32_t*)(fhdr + 8) = w;
                *(uint32_t*)(fhdr + 12) = h;
                *(uint32_t*)(fhdr + 16) = target_fps * 1000u;
                *(uint32_t*)(fhdr + 20) = 0;
                fwrite(fhdr, 1, 24, qf);
                file_bytes.store(24, std::memory_order_relaxed);
                uint64_t interval_ns = 1000000000ULL / target_fps;
                uint64_t next_ns = start_ns + interval_ns;
                uint32_t fidx = 0;
                bool has_prev_bgra = false;
                uint64_t cap_start_ns = qpc_now_ns();
                uint64_t cap_paused_ns = 0;
                uint64_t cap_pause_at = 0;
                while (running.load(std::memory_order_acquire)) {
                    uint64_t now = qpc_now_ns();
                    if (now < next_ns) {
                        uint64_t ms = (next_ns - now) / 1000000ULL;
                        if (ms > 1) Sleep((DWORD)(ms - 1));
                    }
                    if (paused.load(std::memory_order_relaxed)) {
                        if (cap_pause_at == 0) cap_pause_at = qpc_now_ns();
                        Sleep(10);
                        continue;
                    }
                    if (cap_pause_at != 0) {
                        uint64_t rn = qpc_now_ns();
                        if (rn > cap_pause_at) cap_paused_ns += (rn - cap_pause_at);
                        cap_pause_at = 0;
                        next_ns = rn + interval_ns;
                    }
                    uint64_t cur_t = qpc_now_ns();
                    uint64_t dur_base = start_ns + cap_paused_ns;
                    duration_ns.store((cur_t > dur_base) ? (cur_t - dur_base) : 0, std::memory_order_relaxed);

                    bool new_frame = false;
                    if (use_dxgi && staging) {
                        ID3D11Texture2D* tex = qdxgi.acquire(4);
                        if (tex) {
                            qdxgi.context->CopyResource(staging, tex);
                            D3D11_MAPPED_SUBRESOURCE mr = {};
                            if (SUCCEEDED(qdxgi.context->Map(staging, 0, D3D11_MAP_READ, 0, &mr))) {
                                const uint8_t* src_row = (const uint8_t*)mr.pData;
                                for (uint32_t row = 0; row < h; row++) {
                                    memcpy(bgra.data() + (size_t)row * w * 4, src_row + (size_t)row * mr.RowPitch, (size_t)w * 4);
                                }
                                qdxgi.context->Unmap(staging, 0);
                                new_frame = true;
                                has_prev_bgra = true;
                            }
                        }
                    }
                    if (!new_frame && !has_prev_bgra) {
                        qneo_fast_capture_bgra(bgra.data(), w, h);
                        new_frame = true;
                        has_prev_bgra = true;
                    }

                    if (!new_frame && fidx > 0) {
                        uint8_t ft = 3; uint32_t sz32 = 0;
                        fwrite(&ft, 1, 1, qf); fwrite(&sz32, 1, 4, qf);
                        file_bytes.fetch_add(5, std::memory_order_relaxed);
                    } else {
                        qneo_fast_bgra_to_i420(bgra.data(), w, h, i420.data(), i420_sz);
                        const uint8_t* cy = i420.data();
                        const uint8_t* cu = cy + y_sz;
                        const uint8_t* cv = cu + uv_sz;
                        if (fidx == 0) {
                            uint64_t plen = qneo_fast_rle_encode(i420.data(), i420_sz, pkt_y.data(), pkt_cap);
                            uint8_t ft = 1; uint32_t sz32 = (uint32_t)plen;
                            fwrite(&ft, 1, 1, qf); fwrite(&sz32, 1, 4, qf); fwrite(pkt_y.data(), 1, (size_t)plen, qf);
                            file_bytes.fetch_add(5 + plen, std::memory_order_relaxed);
                            memcpy(prev_y.data(), cy, y_sz);
                            memcpy(prev_u.data(), cu, uv_sz);
                            memcpy(prev_v.data(), cv, uv_sz);
                        } else {
                            uint32_t dy = 0, du = 0, dv = 0;
                            uint64_t ly = qneo_fast_tile_delta_encode(prev_y.data(), cy, w, h, 16, pkt_y.data(), pkt_cap, &dy);
                            uint64_t lu = qneo_fast_tile_delta_encode(prev_u.data(), cu, w / 2, h / 2, 8, pkt_u.data(), pkt_u.size(), &du);
                            uint64_t lv = qneo_fast_tile_delta_encode(prev_v.data(), cv, w / 2, h / 2, 8, pkt_v.data(), pkt_v.size(), &dv);
                            if (dy == 0 && du == 0 && dv == 0) {
                                uint8_t ft = 3; uint32_t sz32 = 0;
                                fwrite(&ft, 1, 1, qf); fwrite(&sz32, 1, 4, qf);
                                file_bytes.fetch_add(5, std::memory_order_relaxed);
                            } else {
                                uint8_t ft = 2; uint32_t lens[3] = { (uint32_t)ly, (uint32_t)lu, (uint32_t)lv };
                                fwrite(&ft, 1, 1, qf); fwrite(lens, 4, 3, qf);
                                if (ly > 0) fwrite(pkt_y.data(), 1, (size_t)ly, qf);
                                if (lu > 0) fwrite(pkt_u.data(), 1, (size_t)lu, qf);
                                if (lv > 0) fwrite(pkt_v.data(), 1, (size_t)lv, qf);
                                file_bytes.fetch_add(13 + ly + lu + lv, std::memory_order_relaxed);
                                memcpy(prev_y.data(), cy, y_sz);
                                memcpy(prev_u.data(), cu, uv_sz);
                                memcpy(prev_v.data(), cv, uv_sz);
                            }
                        }
                    }
                    fidx++;
                    captured_frames.fetch_add(1, std::memory_order_relaxed);
                    encoded_frames.fetch_add(1, std::memory_order_relaxed);
                    next_ns += interval_ns;
                    if (qpc_now_ns() > next_ns + interval_ns * 2) next_ns = qpc_now_ns() + interval_ns;
                }
                uint64_t end_t = qpc_now_ns();
                uint64_t active_base = cap_start_ns + cap_paused_ns;
                double elapsed_s = (end_t > active_base) ? ((double)(end_t - active_base) / 1e9) : 0.0;
                uint32_t fps_milli = (elapsed_s > 0.05) ? (uint32_t)(((double)fidx / elapsed_s) * 1000.0) : (target_fps * 1000u);
                if (fps_milli < 1000u) fps_milli = 1000u;
                fseek(qf, 16, SEEK_SET);
                fwrite(&fps_milli, 1, 4, qf);
                fwrite(&fidx, 1, 4, qf);
                fflush(qf);
                fclose(qf);
                if (staging) staging->Release();
                qdxgi.destroy();
                uint32_t waited = 0;
                while (!qneo_audio_done.load(std::memory_order_acquire) && waited < 300) {
                    Sleep(10);
                    waited++;
                }
                qneo_transcoding.store(true, std::memory_order_release);
                if (fidx >= 2) {
                    qneo_transcode_file_to_mp4_ex(qneo_file_path.c_str(), qneo_wav_path.c_str(), qneo_mp4_path.c_str());
                }
                qneo_transcoding.store(false, std::memory_order_release);
            });
            return true;
        }
        qneo_mode = false;

        if (!dxgi.init((uint32_t)std::max(0, st.selected_monitor))) {
            return false;
        }
        uint32_t cap_w = dxgi.width;
        uint32_t cap_h = dxgi.height;
        if (st.capture_type != 0 && target_hwnd && wgc_is_supported()) {
            WgcConfig wc = { 0, 0, st.capture_cursor, false };
            wgc = wgc_capture_create_window(target_hwnd, dxgi.device, dxgi.context, &wc);
            if (wgc) {
                wgc_capture_get_size(wgc, &cap_w, &cap_h);
                if (cap_w == 0 || cap_h == 0) { cap_w = dxgi.width; cap_h = dxgi.height; }
                D3D11_TEXTURE2D_DESC td = {};
                td.Width = cap_w;
                td.Height = cap_h;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                dxgi.device->CreateTexture2D(&td, nullptr, &wgc_tex);
            }
        }
        (void)target_hmon;

        uint32_t enc_w = cap_w;
        uint32_t enc_h = cap_h;
        if (st.output_resolution == 1) { enc_w = 1920; enc_h = 1080; }
        else if (st.output_resolution == 2) { enc_w = 1280; enc_h = 720; }
        else if (st.output_resolution == 3) { enc_w = 854; enc_h = 480; }
        enc_w = (enc_w + 1u) & ~1u;
        enc_h = (enc_h + 1u) & ~1u;

        VideoEncoderConfig ec = {};
        ec.codec = (BridgeCodecType)clamp_v(st.video_codec, 0, 3);
        switch (st.encoder_choice) {
            case 0: case 1: ec.backend = BACKEND_QSV; break;
            case 2: ec.backend = BACKEND_INTEL_MSDK; break;
            case 3: ec.backend = (st.encoder_backend == 1) ? BACKEND_AMF : BACKEND_NVENC; break;
            case 4: ec.backend = BACKEND_WMF; break;
            case 5: ec.backend = BACKEND_OPENH264; break;
            case 6: ec.backend = BACKEND_SOFTWARE; break;
            case 7: ec.backend = BACKEND_SOFTWARE; ec.codec = CODEC_MJPEG; break;
            default: ec.backend = BACKEND_AUTO; break;
        }
        ec.rate_control = (BridgeRateControl)clamp_v(st.rate_control, 0, 3);
        ec.width = enc_w;
        ec.height = enc_h;
        ec.src_width = cap_w;
        ec.src_height = cap_h;
        ec.fps = (uint32_t)clamp_v(st.target_fps, 10, 240);
        ec.quality_cqp = (uint32_t)clamp_v(st.quality_cqp, 0, 51);
        ec.bitrate_kbps = st.target_bitrate_kbps > 0 ? st.target_bitrate_kbps : 15000;
        ec.keyframe_interval_secs = (uint32_t)clamp_v(st.keyframe_interval_secs, 1, 10);
        ec.preset = "ultrafast";
        ec.d3d11_device = dxgi.device;
        ec.d3d11_context = dxgi.context;
        ec.color_range = (uint32_t)st.color_range;
        ec.capture_cursor = st.capture_cursor && (wgc == nullptr);
        ec.qsv_low_power = st.qsv_low_power ? 1u : 0u;
        ec.qsv_async_depth = (uint32_t)std::max(1, st.qsv_async_depth);
        ec.wmf_scenario = (uint32_t)st.wmf_scenario;
        ec.wmf_rate_control = (uint32_t)st.wmf_rate_control;
        ec.wmf_quality = (uint32_t)st.wmf_quality;
        ec.wmf_hw_encoding = st.wmf_hw_encoding ? 1u : 0u;
        ec.x264_tune = (uint32_t)st.x264_tune;
        ec.x264_profile = (uint32_t)st.x264_profile;
        ec.x264_threads = (uint32_t)st.x264_threads;
        ec.openh264_slices = (uint32_t)std::max(1, st.openh264_slices);
        ec.mjpeg_qscale = (uint32_t)std::max(1, st.mjpeg_quality);
        ec.mjpeg_huffman = (uint32_t)st.mjpeg_huffman;
        ec.low_end_mode = st.low_end_mode ? 1u : 0u;

        enc = ffmpeg_encoder_create(&ec, on_packet, this);
        if (!enc) {
            cleanup();
            return false;
        }

        bool has_audio = st.record_system_audio || st.record_microphone;
        MuxerAudioStreamConfig ac = { 48000, 2, 192, st.separate_audio_tracks ? 2u : 0u };
        if (!st.stream_enabled || st.stream_record_local) {
            mux = ffmpeg_muxer_create(out_path.c_str(), enc, has_audio ? &ac : nullptr);
            if (!mux) {
                cleanup();
                return false;
            }
        }
        if (st.stream_enabled && st.stream_url[0] != '\0') {
            std::string url = st.stream_url;
            if (st.stream_key[0] != '\0') {
                if (!url.empty() && url.back() != '/') url.push_back('/');
                url += st.stream_key;
            }
            stream_mux = ffmpeg_muxer_create_stream(url.c_str(), enc, 160);
            if (stream_mux) stream_live.store(true, std::memory_order_release);
        }

        timeBeginPeriod(1);
        start_ns = qpc_now_ns();
        running.store(true, std::memory_order_release);

        uint32_t target_fps = ec.fps;
        bool low_end = st.low_end_mode;
        bool rec_sys = st.record_system_audio;
        bool rec_mic = st.record_microphone;
        float sys_vol = st.system_volume;
        float mic_vol = st.mic_volume;

        cap_thread = std::thread([this, target_fps, low_end, cap_w, cap_h]() {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            uint64_t interval_ns = 1000000000ULL / (target_fps > 0 ? target_fps : 60);
            uint64_t next_ns = start_ns + interval_ns;
            uint64_t paused_total = 0;
            uint64_t pause_at = 0;
            bool has_frame = false;

            while (running.load(std::memory_order_acquire)) {
                if (paused.load(std::memory_order_relaxed)) {
                    if (pause_at == 0) pause_at = qpc_now_ns();
                    Sleep(5);
                    continue;
                }
                if (pause_at != 0) {
                    paused_total += (qpc_now_ns() - pause_at);
                    pause_at = 0;
                    next_ns = qpc_now_ns() + interval_ns;
                }
                uint64_t now = qpc_now_ns();
                if (now < next_ns) {
                    uint64_t diff_ms = (next_ns - now) / 1000000ULL;
                    if (diff_ms > 1) Sleep((DWORD)(diff_ms - 1));
                    while (qpc_now_ns() < next_ns) { SwitchToThread(); }
                }
                now = qpc_now_ns();
                uint64_t pts = (now > start_ns + paused_total) ? (now - start_ns - paused_total) : 0;
                duration_ns.store(pts, std::memory_order_relaxed);

                ID3D11Texture2D* tex = nullptr;
                if (wgc && wgc_tex) {
                    uint32_t ww = cap_w, wh = cap_h;
                    if (wgc_capture_acquire_frame(wgc, wgc_tex, 2, &ww, &wh)) {
                        tex = wgc_tex;
                    }
                } else {
                    tex = dxgi.acquire(2);
                }

                if (tex) {
                    has_frame = true;
                    captured_frames.fetch_add(1, std::memory_order_relaxed);
                    if (imgui_camera_is_enabled()) {
                        imgui_camera_composite_d3d11(tex, (int)cap_w, (int)cap_h);
                    }
                    if (!low_end && imgui_is_preview_enabled() && (captured_frames.load() % 2 == 0)) {
                        imgui_update_preview_d3d11(tex, (int)cap_w, (int)cap_h);
                    }
                    ffmpeg_encoder_send_d3d11_texture(enc, tex, (int64_t)pts);
                } else if (has_frame) {
                    captured_frames.fetch_add(1, std::memory_order_relaxed);
                    ffmpeg_encoder_repeat_last_frame(enc, (int64_t)pts);
                }
                next_ns += interval_ns;
                if (now > next_ns + interval_ns * 2) next_ns = now + interval_ns;
            }
            if (enc) ffmpeg_encoder_flush(enc);
        });

        aud_thread = std::thread([this, rec_sys, rec_mic, sys_vol, mic_vol]() {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            WasapiCap sys_cap;
            WasapiCap mic_cap;
            if (rec_sys) sys_cap.init(eRender, true, L"");
            if (rec_mic) mic_cap.init(eCapture, false, L"");
            std::vector<float> sbuf(4096, 0.0f);
            std::vector<float> mbuf(4096, 0.0f);
            std::vector<float> mix(4096, 0.0f);

            while (running.load(std::memory_order_acquire)) {
                if (paused.load(std::memory_order_relaxed)) {
                    Sleep(5);
                    continue;
                }
                float sp = 0.0f, mp = 0.0f;
                uint32_t sn = sys_cap.ok ? sys_cap.read_stereo_f32(sbuf.data(), (uint32_t)sbuf.size(), &sp, sys_vol) : 0;
                uint32_t mn = mic_cap.ok ? mic_cap.read_stereo_f32(mbuf.data(), (uint32_t)mbuf.size(), &mp, mic_vol) : 0;
                sys_peak.store(sp, std::memory_order_relaxed);
                mic_peak.store(mp, std::memory_order_relaxed);
                uint32_t n = std::max(sn, mn);
                if (n >= 2) {
                    for (uint32_t i = 0; i < n; i++) {
                        float v = ((i < sn) ? sbuf[i] : 0.0f) + ((i < mn) ? mbuf[i] : 0.0f);
                        mix[i] = clamp_v(v, -1.0f, 1.0f);
                    }
                    std::lock_guard<std::mutex> lk(mux_mutex);
                    if (mux) ffmpeg_muxer_write_audio_samples_track(mux, 0, mix.data(), n / 2, 0);
                    if (stream_mux) ffmpeg_muxer_write_audio_samples_track(stream_mux, 0, mix.data(), n / 2, 0);
                } else {
                    Sleep(4);
                }
            }
            sys_cap.destroy();
            mic_cap.destroy();
            CoUninitialize();
        });

        return true;
    }

    void stop() {
        if (!running.exchange(false, std::memory_order_acq_rel)) return;
        if (cap_thread.joinable()) cap_thread.join();
        if (aud_thread.joinable()) aud_thread.join();
        timeEndPeriod(1);
        cleanup();
        stream_live.store(false, std::memory_order_release);
    }

    void cleanup() {
        if (stream_mux) { ffmpeg_muxer_close(stream_mux); stream_mux = nullptr; }
        if (mux) { ffmpeg_muxer_close(mux); mux = nullptr; }
        if (enc) { ffmpeg_encoder_destroy(enc); enc = nullptr; }
        if (wgc_tex) { wgc_tex->Release(); wgc_tex = nullptr; }
        if (wgc) { wgc_capture_destroy(wgc); wgc = nullptr; }
        dxgi.destroy();
    }
};

extern "C" void lifescreen_dsp_test_mic_process_ex(
    float* samples,
    uint32_t frame_count,
    uint32_t channels,
    float sample_rate,
    bool noise_suppression,
    uint32_t ns_mode,
    float ns_strength,
    bool compressor,
    float comp_amount,
    float gain_db,
    float volume
) {
    (void)sample_rate;
    (void)ns_mode;
    uint32_t total = frame_count * channels;
    if (!samples || total == 0) return;
    float gain = std::pow(10.0f, gain_db / 20.0f) * volume;
    float gate_thr = noise_suppression ? (0.005f + 0.03f * clamp_v(ns_strength, 0.0f, 1.0f)) : 0.0f;
    float comp_thr = compressor ? (0.65f - 0.35f * clamp_v(comp_amount, 0.0f, 1.0f)) : 1.0f;
    for (uint32_t i = 0; i < total; i++) {
        float s = samples[i] * gain;
        float a = std::fabs(s);
        if (noise_suppression && a < gate_thr) {
            s *= 0.05f;
        }
        if (compressor && a > comp_thr) {
            float sign = (s < 0.0f) ? -1.0f : 1.0f;
            float excess = a - comp_thr;
            s = sign * (comp_thr + excess / (1.0f + excess * 3.0f));
        }
        samples[i] = clamp_v(s, -1.0f, 1.0f);
    }
}

extern "C" uint32_t ls_host_probe_encoders(void) {
    return ffmpeg_bridge_probe_encoders();
}

extern "C" uint32_t ls_host_monitor_count(void) {
    return (uint32_t)list_monitors().size();
}

extern "C" uint32_t ls_host_window_count(void) {
    return (uint32_t)list_windows().size();
}

extern "C" int32_t ls_host_run_headless(uint32_t secs) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    UiState st = {};
    st.target_fps = 60;
    st.quality_cqp = 20;
    st.target_bitrate_kbps = 15000;
    st.encoder_choice = 6;
    st.record_system_audio = true;
    BloodPipeline pipe;
    bool ok = pipe.start(st, "blood_full_headless.mkv", nullptr, nullptr);
    if (ok) {
        Sleep((secs > 0 ? secs : 2) * 1000);
        pipe.stop();
    }
    printf("Blood headless: ok=%d captured=%llu encoded=%llu bytes=%llu\n",
        ok ? 1 : 0,
        (unsigned long long)pipe.captured_frames.load(),
        (unsigned long long)pipe.encoded_frames.load(),
        (unsigned long long)pipe.file_bytes.load());
    CoUninitialize();
    return ok ? 1 : 0;
}

static LONG WINAPI ls_crash_filter(EXCEPTION_POINTERS* info) {
    HANDLE hf = CreateFileA("lifescreen_blood_crash.log", GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        char buf[256];
        DWORD code = (info && info->ExceptionRecord) ? info->ExceptionRecord->ExceptionCode : 0;
        uintptr_t addr = (info && info->ExceptionRecord) ? (uintptr_t)info->ExceptionRecord->ExceptionAddress : 0;
        int n = snprintf(buf, sizeof(buf), "LifeScreen Blood crash\r\nExceptionCode: 0x%08lX\r\nAddress: 0x%llX\r\nUptimeMs: %llu\r\n",
            (unsigned long)code, (unsigned long long)addr, (unsigned long long)GetTickCount64());
        if (n > 0) {
            DWORD written = 0;
            WriteFile(hf, buf, (DWORD)n, &written, nullptr);
        }
        CloseHandle(hf);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

extern "C" int32_t ls_host_run_app(uint32_t headless_ms) {
    SetUnhandledExceptionFilter(ls_crash_filter);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetProcessDpiAwarenessContext((DPI_AWARENESS_CONTEXT)-4);

    if (!imgui_window_create(1080, 740, "LifeScreen Recorder (Blood 0.0.25)")) {
        CoUninitialize();
        return 0;
    }

    auto mons = list_monitors();
    auto wins = list_windows();
    auto outs = list_audio_devices(eRender);
    auto ins = list_audio_devices(eCapture);

    std::vector<const char*> mon_ptrs, win_ptrs, out_ptrs, in_ptrs;
    for (auto& m : mons) mon_ptrs.push_back(m.label.c_str());
    for (auto& w : wins) win_ptrs.push_back(w.label.c_str());
    out_ptrs.push_back("Default System Device");
    for (auto& d : outs) out_ptrs.push_back(d.name.c_str());
    in_ptrs.push_back("Default Microphone");
    for (auto& d : ins) in_ptrs.push_back(d.name.c_str());

    UiState st = {};
    st.monitor_names = mon_ptrs.empty() ? nullptr : mon_ptrs.data();
    st.monitor_count = (int)mon_ptrs.size();
    st.window_names = win_ptrs.empty() ? nullptr : win_ptrs.data();
    st.window_count = (int)win_ptrs.size();
    st.audio_output_names = out_ptrs.data();
    st.audio_output_count = (int)out_ptrs.size();
    st.audio_input_names = in_ptrs.data();
    st.audio_input_count = (int)in_ptrs.size();

    st.encoder_caps_mask = ffmpeg_bridge_probe_encoders();
    if (st.encoder_caps_mask & ENCODER_CAP_NVENC_H264) { st.encoder_choice = 3; st.encoder_backend = 0; }
    else if (st.encoder_caps_mask & ENCODER_CAP_QSV_H264) { st.encoder_choice = 0; st.encoder_backend = 2; }
    else if (st.encoder_caps_mask & ENCODER_CAP_AMF_H264) { st.encoder_choice = 3; st.encoder_backend = 1; }
    else if (st.encoder_caps_mask & ENCODER_CAP_WMF_H264) { st.encoder_choice = 4; st.encoder_backend = 3; }
    else { st.encoder_choice = 6; st.encoder_backend = 3; }

    st.capture_cursor = true;
    st.target_fps = 60;
    st.quality_cqp = 20;
    st.target_bitrate_kbps = 15000;
    st.encoder_preset = 1;
    st.keyframe_interval_secs = 2;
    st.qsv_low_power = true;
    st.qsv_async_depth = 4;
    st.wmf_scenario = 1;
    st.wmf_rate_control = 2;
    st.wmf_quality = 70;
    st.wmf_hw_encoding = true;
    st.openh264_slices = 1;
    st.mjpeg_quality = 3;
    st.mjpeg_huffman = 1;
    st.show_overlay_indicator = true;
    st.record_system_audio = true;
    st.record_microphone = true;
    st.system_volume = 1.0f;
    st.mic_volume = 1.0f;
    st.system_volume2 = 1.0f;
    st.mic_volume2 = 1.0f;
    st.mic_ns_strength = 0.65f;
    st.mic_comp_amount = 0.5f;
    st.sys_comp_amount = 0.5f;
    st.camera_pos_x = 0.80f;
    st.camera_pos_y = 0.75f;
    st.camera_margin_px = 24;
    st.camera_size_pct = 0.22f;
    st.camera_shape = 1;
    st.camera_corner_radius = 16.0f;
    st.camera_border_thickness = 3.0f;
    st.camera_border_color = 0x0EA5E9FF;
    st.camera_opacity = 1.0f;
    st.camera_chroma_color = 0x00FF00;
    st.camera_chroma_sim = 0.40f;
    st.camera_chroma_smooth = 0.10f;
    st.camera_contrast = 1.0f;
    st.camera_saturation = 1.0f;
    st.camera_sharpness = 0.25f;
    st.camera_denoise = 0.25f;
    st.stream_record_local = true;
    st.stream_bitrate_kbps = 4500;
    st.preview_width = 1920;
    st.preview_height = 1080;

    wchar_t vid_path[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_MYVIDEO, nullptr, 0, vid_path))) {
        std::string vp = wide_to_utf8(vid_path);
        strncpy(st.output_dir, vp.c_str(), sizeof(st.output_dir) - 1);
    } else {
        strcpy(st.output_dir, ".");
    }

    BloodPipeline pipe;
    DxgiCapture preview;
    uint64_t start_ms = qpc_now_ns() / 1000000ULL;
    uint64_t last_prev_ms = 0;

    while (imgui_window_poll_events()) {
        uint64_t now_ms = qpc_now_ns() / 1000000ULL;
        if (headless_ms > 0 && (now_ms - start_ms) >= headless_ms) break;

        if (imgui_window_poll_start_hotkey()) {
            if (pipe.running.load()) pipe.stop();
            else st.action_start_requested = true;
        }
        if (imgui_window_poll_pause_hotkey()) {
            st.action_pause_toggle_requested = true;
        }

        if (!pipe.running.load() && !st.low_end_mode && imgui_is_preview_enabled() && (now_ms - last_prev_ms >= 33)) {
            last_prev_ms = now_ms;
            if (!preview.ok) preview.init((uint32_t)std::max(0, st.selected_monitor));
            if (preview.ok) {
                ID3D11Texture2D* tex = preview.acquire(2);
                if (tex) {
                    st.preview_width = (int)preview.width;
                    st.preview_height = (int)preview.height;
                    imgui_update_preview_d3d11(tex, (int)preview.width, (int)preview.height);
                }
            }
        }

        if (st.action_refresh_windows_requested) {
            st.action_refresh_windows_requested = false;
            wins = list_windows();
            win_ptrs.clear();
            for (auto& w : wins) win_ptrs.push_back(w.label.c_str());
            st.window_names = win_ptrs.empty() ? nullptr : win_ptrs.data();
            st.window_count = (int)win_ptrs.size();
            if (st.selected_window >= st.window_count) st.selected_window = 0;
        }

        if (st.action_start_requested) {
            st.action_start_requested = false;
            if (!pipe.running.load()) {
                preview.destroy();
                if (st.output_dir[0] != '\0') {
                    SHCreateDirectoryExA(nullptr, st.output_dir, nullptr);
                }
                static const char* exts[] = { "mkv", "mp4", "mov", "webm", "wmv", "flv", "f4v", "m2ts", "mp4" };
                const char* ext = exts[clamp_v(st.container_format, 0, 8)];
                char out_file[512];
                snprintf(out_file, sizeof(out_file), "%s\\LifeScreen_Blood_%llu.%s",
                    st.output_dir[0] ? st.output_dir : ".", (unsigned long long)now_ms, ext);
                strncpy(st.last_recorded_path, out_file, sizeof(st.last_recorded_path) - 1);
                HWND th = (st.selected_window >= 0 && st.selected_window < (int)wins.size()) ? wins[st.selected_window].hwnd : nullptr;
                HMONITOR tm = (st.selected_monitor >= 0 && st.selected_monitor < (int)mons.size()) ? mons[st.selected_monitor].hmon : nullptr;
                pipe.start(st, out_file, th, tm);
            }
        }

        if (st.action_stop_requested) {
            st.action_stop_requested = false;
            pipe.stop();
        }

        if (st.action_pause_toggle_requested) {
            st.action_pause_toggle_requested = false;
            if (pipe.running.load()) pipe.paused.store(!pipe.paused.load());
        }

        if (st.action_open_folder_requested) {
            st.action_open_folder_requested = false;
            ShellExecuteA(nullptr, "open", st.output_dir[0] ? st.output_dir : ".", nullptr, nullptr, SW_SHOWNORMAL);
        }

        st.state = pipe.running.load() ? (pipe.paused.load() ? 3 : 2) : 0;
        st.stream_is_live = pipe.stream_live.load();
        st.duration_sec = (double)pipe.duration_ns.load() / 1e9;
        st.file_bytes = pipe.file_bytes.load();
        st.captured_frames = pipe.captured_frames.load();
        st.encoded_frames = pipe.encoded_frames.load();
        st.dropped_frames = pipe.dropped_frames.load();
        st.current_fps = (st.duration_sec > 0.1) ? (float)(st.encoded_frames / st.duration_sec) : 0.0f;
        st.bitrate_kbps = (st.duration_sec > 0.5) ? (uint32_t)((st.file_bytes * 8.0) / (st.duration_sec * 1000.0)) : 0u;
        st.sys_audio_level = pipe.running.load() ? std::min(1.0f, pipe.sys_peak.load() * st.system_volume) : 0.0f;
        st.mic_audio_level = pipe.running.load() ? std::min(1.0f, pipe.mic_peak.load() * st.mic_volume) : 0.0f;

        imgui_window_begin_frame();
        imgui_window_render_ui(&st);
        imgui_window_present();
    }

    pipe.stop();
    preview.destroy();
    imgui_window_destroy();
    CoUninitialize();
    return 1;
}
