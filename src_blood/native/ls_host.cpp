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
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmsystem.h>
#include <atomic>
#include <thread>
#include <mutex>
#include <vector>
#include <string>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <stdint.h>

#include "ffmpeg_bridge.h"
#include "imgui_bridge.h"
#include "wgc_bridge.h"
#include "process_audio.h"
#include "hook_ipc.h"
#include "audio_dsp_engine.h"

extern "C" {
    int32_t blood_lang_win32_to_index(uint32_t pri, uint32_t sub);
    int32_t blood_is_low_end_hw(uint64_t ram_gb, uint32_t cpu_cores);
    uint64_t blood_calc_frame_slot(uint64_t media_ns, uint64_t interval_ns, uint64_t min_slot);
    uint64_t blood_calc_expected_frames(uint64_t elapsed_ns, uint32_t sample_rate);
    float blood_ui_calc_fps(uint64_t encoded_frames, double duration_sec);
    uint32_t blood_ui_bitrate_kbps(uint64_t file_bytes, double duration_sec);
}

static constexpr uint32_t MIX_SAMPLE_RATE = 48000;
static constexpr size_t MAX_AUDIO_SOURCES = 4;
static constexpr int SOURCE_MIX_TRACK = 0;
static constexpr uint64_t AUDIO_LEAD_LIMIT_FRAMES = 48000 / 2;
static constexpr uint64_t AUDIO_GAP_FILL_FRAMES = 2400;
static constexpr size_t AUDIO_BACKLOG_TRIM_FLOATS = 48000;
static constexpr size_t AUDIO_BACKLOG_KEEP_FLOATS = 9600;
static constexpr size_t FRAME_RING_CAP = 16;

typedef HANDLE (WINAPI *AvSetMmThreadCharacteristicsAFn)(LPCSTR, LPDWORD);
typedef BOOL (WINAPI *AvRevertMmThreadCharacteristicsFn)(HANDLE);

static std::atomic<bool> g_avrt_loaded{false};
static AvSetMmThreadCharacteristicsAFn g_av_set_mm = nullptr;
static AvRevertMmThreadCharacteristicsFn g_av_revert_mm = nullptr;

static HANDLE enter_mmcss(const char* task_name) {
    if (!g_avrt_loaded.load(std::memory_order_acquire)) {
        HMODULE mod = LoadLibraryA("avrt.dll");
        if (mod) {
            g_av_set_mm = reinterpret_cast<AvSetMmThreadCharacteristicsAFn>(GetProcAddress(mod, "AvSetMmThreadCharacteristicsA"));
            g_av_revert_mm = reinterpret_cast<AvRevertMmThreadCharacteristicsFn>(GetProcAddress(mod, "AvRevertMmThreadCharacteristics"));
        }
        g_avrt_loaded.store(true, std::memory_order_release);
    }
    if (g_av_set_mm) {
        DWORD idx = 0;
        return g_av_set_mm(task_name, &idx);
    }
    return nullptr;
}

static void leave_mmcss(HANDLE h) {
    if (h && g_av_revert_mm) {
        g_av_revert_mm(h);
    }
}

template <typename T>
static inline T clamp_v(T v, T lo, T hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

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

static void sleep_precise_until(uint64_t target_ns) {
    uint64_t now = qpc_now_ns();
    if (now >= target_ns) return;
    uint64_t remain_ns = target_ns - now;
    if (remain_ns > 2000000ULL) {
        Sleep((DWORD)((remain_ns - 1000000ULL) / 1000000ULL));
    }
    while (qpc_now_ns() < target_ns) {
        SwitchToThread();
    }
}

static std::string wide_to_utf8(const wchar_t* ws) {
    if (!ws || !*ws) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, &out[0], n, nullptr, nullptr);
    return out;
}

static std::string get_config_dir() {
    char buf[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableA("APPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH - 32) {
        std::string d = std::string(buf) + "\\LifeScreen";
        SHCreateDirectoryExA(nullptr, d.c_str(), nullptr);
        return d;
    }
    return ".";
}

static std::string get_config_path() {
    return get_config_dir() + "\\config.json";
}

static const char* const LANG_CODES[18] = {
    "en", "uk", "zh", "de", "fr", "pl",
    "pt-BR", "zh-TW", "ja", "ko", "ro-MD", "ro",
    "es", "nb", "en-GB", "hi", "ar", "he"
};

static int lang_index_from_code(const std::string& code) {
    for (int i = 0; i < 18; i++) {
        if (code == LANG_CODES[i]) return i;
    }
    if (code.rfind("pt", 0) == 0) return 6;
    if (code.rfind("zh-TW", 0) == 0 || code.rfind("zh-HK", 0) == 0 || code.rfind("zh-Hant", 0) == 0) return 7;
    if (code.rfind("zh", 0) == 0) return 2;
    if (code.rfind("uk", 0) == 0) return 1;
    if (code.rfind("de", 0) == 0) return 3;
    if (code.rfind("fr", 0) == 0) return 4;
    if (code.rfind("pl", 0) == 0) return 5;
    if (code.rfind("ja", 0) == 0) return 8;
    if (code.rfind("ko", 0) == 0) return 9;
    if (code.rfind("mo", 0) == 0 || code.rfind("ro-MD", 0) == 0) return 10;
    if (code.rfind("ro", 0) == 0) return 11;
    if (code.rfind("es", 0) == 0) return 12;
    if (code.rfind("nb", 0) == 0 || code.rfind("no", 0) == 0 || code.rfind("nn", 0) == 0) return 13;
    if (code.rfind("en-GB", 0) == 0) return 14;
    if (code.rfind("hi", 0) == 0) return 15;
    if (code.rfind("ar", 0) == 0) return 16;
    if (code.rfind("he", 0) == 0 || code.rfind("iw", 0) == 0) return 17;
    return 0;
}

static int detect_system_language() {
    wchar_t loc[LOCALE_NAME_MAX_LENGTH] = {0};
    if (GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH) > 0) {
        std::string s = wide_to_utf8(loc);
        if (!s.empty()) {
            int idx = lang_index_from_code(s);
            if (idx != 0 || s.rfind("en", 0) == 0) return idx;
        }
    }
    LANGID lid = GetUserDefaultUILanguage();
    return blood_lang_win32_to_index((uint32_t)PRIMARYLANGID(lid), (uint32_t)SUBLANGID(lid));
}

static bool detect_low_end_hardware() {
    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    uint64_t ram_gb = 8;
    if (GlobalMemoryStatusEx(&ms)) {
        ram_gb = ms.ullTotalPhys / (1024ULL * 1024ULL * 1024ULL);
    }
    SYSTEM_INFO si = {};
    GetSystemInfo(&si);
    return blood_is_low_end_hw(ram_gb, (uint32_t)si.dwNumberOfProcessors) != 0;
}

static std::string json_escape(const char* s) {
    std::string out;
    if (!s) return out;
    for (; *s; s++) {
        if (*s == '\\' || *s == '"') { out.push_back('\\'); out.push_back(*s); }
        else if (*s == '\n') out += "\\n";
        else if (*s == '\r') out += "\\r";
        else out.push_back(*s);
    }
    return out;
}

static bool json_get_raw(const std::string& j, const char* key, std::string& val) {
    std::string pat = std::string("\"") + key + "\"";
    size_t pos = j.find(pat);
    if (pos == std::string::npos) return false;
    pos = j.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    pos++;
    while (pos < j.size() && (j[pos] == ' ' || j[pos] == '\t' || j[pos] == '\r' || j[pos] == '\n')) pos++;
    if (pos >= j.size()) return false;
    if (j[pos] == '"') {
        pos++;
        val.clear();
        while (pos < j.size() && j[pos] != '"') {
            if (j[pos] == '\\' && pos + 1 < j.size()) {
                pos++;
                if (j[pos] == 'n') val.push_back('\n');
                else if (j[pos] == 'r') val.push_back('\r');
                else val.push_back(j[pos]);
            } else {
                val.push_back(j[pos]);
            }
            pos++;
        }
        return true;
    }
    size_t end = pos;
    while (end < j.size() && j[end] != ',' && j[end] != '}' && j[end] != '\n' && j[end] != '\r' && j[end] != ' ') end++;
    val = j.substr(pos, end - pos);
    return true;
}

static void save_config(const UiState& st) {
    std::string path = get_config_path();
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    int li = clamp_v(st.language, 0, 17);
    fprintf(f,
        "{\n"
        "  \"version\": 1,\n"
        "  \"language\": \"%s\",\n"
        "  \"output_dir\": \"%s\",\n"
        "  \"target_fps\": %d,\n"
        "  \"quality_cqp\": %d,\n"
        "  \"target_bitrate_kbps\": %u,\n"
        "  \"encoder_choice\": %d,\n"
        "  \"encoder_backend\": %d,\n"
        "  \"video_codec\": %d,\n"
        "  \"rate_control\": %d,\n"
        "  \"container_format\": %d,\n"
        "  \"output_resolution\": %d,\n"
        "  \"color_range\": %d,\n"
        "  \"keyframe_interval_secs\": %d,\n"
        "  \"capture_cursor\": %s,\n"
        "  \"low_end_mode\": %s,\n"
        "  \"show_overlay_indicator\": %s,\n"
        "  \"hotkey_start_stop_preset\": %d,\n"
        "  \"record_system_audio\": %s,\n"
        "  \"record_microphone\": %s,\n"
        "  \"record_system_audio2\": %s,\n"
        "  \"record_microphone2\": %s,\n"
        "  \"system_volume\": %.3f,\n"
        "  \"mic_volume\": %.3f,\n"
        "  \"system_volume2\": %.3f,\n"
        "  \"mic_volume2\": %.3f,\n"
        "  \"separate_audio_tracks\": %s,\n"
        "  \"save_separate_audio_file\": %s,\n"
        "  \"mic_noise_suppression\": %s,\n"
        "  \"mic_ns_mode\": %d,\n"
        "  \"mic_ns_strength\": %.3f,\n"
        "  \"mic_compressor\": %s,\n"
        "  \"mic_comp_amount\": %.3f,\n"
        "  \"mic_gain_db\": %.3f,\n"
        "  \"sys_audio_mode\": %d,\n"
        "  \"sys_clarity_filter\": %s,\n"
        "  \"sys_compressor\": %s,\n"
        "  \"sys_comp_amount\": %.3f,\n"
        "  \"sys_gain_db\": %.3f,\n"
        "  \"stream_service\": %d,\n"
        "  \"stream_url\": \"%s\",\n"
        "  \"stream_record_local\": %s,\n"
        "  \"stream_bitrate_kbps\": %d,\n"
        "  \"close_to_tray\": %s\n"
        "}\n",
        LANG_CODES[li],
        json_escape(st.output_dir).c_str(),
        st.target_fps,
        st.quality_cqp,
        st.target_bitrate_kbps,
        st.encoder_choice,
        st.encoder_backend,
        st.video_codec,
        st.rate_control,
        st.container_format,
        st.output_resolution,
        st.color_range,
        st.keyframe_interval_secs,
        st.capture_cursor ? "true" : "false",
        st.low_end_mode ? "true" : "false",
        st.show_overlay_indicator ? "true" : "false",
        st.hotkey_start_stop_preset,
        st.record_system_audio ? "true" : "false",
        st.record_microphone ? "true" : "false",
        st.record_system_audio2 ? "true" : "false",
        st.record_microphone2 ? "true" : "false",
        st.system_volume,
        st.mic_volume,
        st.system_volume2,
        st.mic_volume2,
        st.separate_audio_tracks ? "true" : "false",
        st.save_separate_audio_file ? "true" : "false",
        st.mic_noise_suppression ? "true" : "false",
        st.mic_ns_mode,
        st.mic_ns_strength,
        st.mic_compressor ? "true" : "false",
        st.mic_comp_amount,
        st.mic_gain_db,
        st.sys_audio_mode,
        st.sys_clarity_filter ? "true" : "false",
        st.sys_compressor ? "true" : "false",
        st.sys_comp_amount,
        st.sys_gain_db,
        st.stream_service,
        json_escape(st.stream_url).c_str(),
        st.stream_record_local ? "true" : "false",
        st.stream_bitrate_kbps,
        st.close_to_tray ? "true" : "false"
    );
    fclose(f);
}

static void load_config(UiState& st) {
    std::string path = get_config_path();
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 262144) { fclose(f); return; }
    std::string j((size_t)sz, '\0');
    fread(&j[0], 1, (size_t)sz, f);
    fclose(f);

    std::string v;
    if (json_get_raw(j, "language", v)) st.language = lang_index_from_code(v);
    if (json_get_raw(j, "output_dir", v) && !v.empty()) {
        strncpy(st.output_dir, v.c_str(), sizeof(st.output_dir) - 1);
    }
    if (json_get_raw(j, "target_fps", v)) st.target_fps = clamp_v(atoi(v.c_str()), 10, 240);
    if (json_get_raw(j, "quality_cqp", v)) st.quality_cqp = clamp_v(atoi(v.c_str()), 0, 51);
    if (json_get_raw(j, "target_bitrate_kbps", v)) st.target_bitrate_kbps = (uint32_t)clamp_v(atoi(v.c_str()), 500, 200000);
    if (json_get_raw(j, "encoder_choice", v)) st.encoder_choice = clamp_v(atoi(v.c_str()), 0, 7);
    if (json_get_raw(j, "encoder_backend", v)) st.encoder_backend = clamp_v(atoi(v.c_str()), 0, 3);
    if (json_get_raw(j, "video_codec", v)) st.video_codec = clamp_v(atoi(v.c_str()), 0, 3);
    if (json_get_raw(j, "rate_control", v)) st.rate_control = clamp_v(atoi(v.c_str()), 0, 3);
    if (json_get_raw(j, "container_format", v)) st.container_format = clamp_v(atoi(v.c_str()), 0, 7);
    if (json_get_raw(j, "output_resolution", v)) st.output_resolution = clamp_v(atoi(v.c_str()), 0, 3);
    if (json_get_raw(j, "color_range", v)) st.color_range = clamp_v(atoi(v.c_str()), 0, 1);
    if (json_get_raw(j, "keyframe_interval_secs", v)) st.keyframe_interval_secs = clamp_v(atoi(v.c_str()), 1, 10);
    if (json_get_raw(j, "capture_cursor", v)) st.capture_cursor = (v == "true");
    if (json_get_raw(j, "low_end_mode", v)) st.low_end_mode = (v == "true");
    if (json_get_raw(j, "show_overlay_indicator", v)) st.show_overlay_indicator = (v == "true");
    if (json_get_raw(j, "hotkey_start_stop_preset", v)) st.hotkey_start_stop_preset = clamp_v(atoi(v.c_str()), 0, 3);
    if (json_get_raw(j, "record_system_audio", v)) st.record_system_audio = (v == "true");
    if (json_get_raw(j, "record_microphone", v)) st.record_microphone = (v == "true");
    if (json_get_raw(j, "record_system_audio2", v)) st.record_system_audio2 = (v == "true");
    if (json_get_raw(j, "record_microphone2", v)) st.record_microphone2 = (v == "true");
    if (json_get_raw(j, "system_volume", v)) st.system_volume = clamp_v((float)atof(v.c_str()), 0.0f, 2.0f);
    if (json_get_raw(j, "mic_volume", v)) st.mic_volume = clamp_v((float)atof(v.c_str()), 0.0f, 2.0f);
    if (json_get_raw(j, "system_volume2", v)) st.system_volume2 = clamp_v((float)atof(v.c_str()), 0.0f, 2.0f);
    if (json_get_raw(j, "mic_volume2", v)) st.mic_volume2 = clamp_v((float)atof(v.c_str()), 0.0f, 2.0f);
    if (json_get_raw(j, "separate_audio_tracks", v)) st.separate_audio_tracks = (v == "true");
    if (json_get_raw(j, "save_separate_audio_file", v)) st.save_separate_audio_file = (v == "true");
    if (json_get_raw(j, "mic_noise_suppression", v)) st.mic_noise_suppression = (v == "true");
    if (json_get_raw(j, "mic_ns_mode", v)) st.mic_ns_mode = clamp_v(atoi(v.c_str()), 0, 2);
    if (json_get_raw(j, "mic_ns_strength", v)) st.mic_ns_strength = clamp_v((float)atof(v.c_str()), 0.0f, 1.0f);
    if (json_get_raw(j, "mic_compressor", v)) st.mic_compressor = (v == "true");
    if (json_get_raw(j, "mic_comp_amount", v)) st.mic_comp_amount = clamp_v((float)atof(v.c_str()), 0.0f, 1.0f);
    if (json_get_raw(j, "mic_gain_db", v)) st.mic_gain_db = clamp_v((float)atof(v.c_str()), -24.0f, 24.0f);
    if (json_get_raw(j, "sys_audio_mode", v)) st.sys_audio_mode = clamp_v(atoi(v.c_str()), 0, 2);
    if (json_get_raw(j, "sys_clarity_filter", v)) st.sys_clarity_filter = (v == "true");
    if (json_get_raw(j, "sys_compressor", v)) st.sys_compressor = (v == "true");
    if (json_get_raw(j, "sys_comp_amount", v)) st.sys_comp_amount = clamp_v((float)atof(v.c_str()), 0.0f, 1.0f);
    if (json_get_raw(j, "sys_gain_db", v)) st.sys_gain_db = clamp_v((float)atof(v.c_str()), -24.0f, 24.0f);
    if (json_get_raw(j, "stream_service", v)) st.stream_service = clamp_v(atoi(v.c_str()), 0, 5);
    if (json_get_raw(j, "stream_url", v)) strncpy(st.stream_url, v.c_str(), sizeof(st.stream_url) - 1);
    if (json_get_raw(j, "stream_record_local", v)) st.stream_record_local = (v == "true");
    if (json_get_raw(j, "stream_bitrate_kbps", v)) st.stream_bitrate_kbps = clamp_v(atoi(v.c_str()), 500, 50000);
    if (json_get_raw(j, "close_to_tray", v)) st.close_to_tray = (v == "true");
}

struct WavWriter {
    FILE* f = nullptr;
    uint32_t sample_rate = 48000;
    uint16_t channels = 2;
    uint32_t data_bytes = 0;

    bool create(const char* path, uint32_t sr, uint16_t ch) {
        sample_rate = sr;
        channels = ch;
        data_bytes = 0;
        f = fopen(path, "wb");
        if (!f) return false;
        write_header();
        return true;
    }

    void write_header() {
        if (!f) return;
        uint8_t h[44];
        uint32_t riff = data_bytes + 36;
        uint16_t ba = channels * 2;
        uint32_t br = sample_rate * ba;
        uint32_t s1 = 16;
        uint16_t pcm = 1;
        uint16_t bps = 16;
        memcpy(h + 0, "RIFF", 4);
        memcpy(h + 4, &riff, 4);
        memcpy(h + 8, "WAVE", 4);
        memcpy(h + 12, "fmt ", 4);
        memcpy(h + 16, &s1, 4);
        memcpy(h + 20, &pcm, 2);
        memcpy(h + 22, &channels, 2);
        memcpy(h + 24, &sample_rate, 4);
        memcpy(h + 28, &br, 4);
        memcpy(h + 32, &ba, 2);
        memcpy(h + 34, &bps, 2);
        memcpy(h + 36, "data", 4);
        memcpy(h + 40, &data_bytes, 4);
        fseek(f, 0, SEEK_SET);
        fwrite(h, 1, 44, f);
    }

    void write_samples_f32(const float* samples, size_t count) {
        if (!f || !samples || count == 0) return;
        int16_t tmp[2048];
        size_t pos = 0;
        while (pos < count) {
            size_t chunk = std::min<size_t>(count - pos, 2048);
            for (size_t i = 0; i < chunk; i++) {
                float v = clamp_v(samples[pos + i], -1.0f, 1.0f);
                tmp[i] = (int16_t)(v * 32767.0f);
            }
            size_t wr = fwrite(tmp, sizeof(int16_t), chunk, f);
            data_bytes += (uint32_t)(wr * 2);
            pos += chunk;
            if (wr < chunk) break;
        }
    }

    void close() {
        if (!f) return;
        write_header();
        fflush(f);
        fclose(f);
        f = nullptr;
    }
};

struct StereoFifo {
    std::vector<float> buf;
    size_t read_pos = 0;
    size_t write_pos = 0;
    size_t count = 0;

    explicit StereoFifo(size_t cap = 65536) : buf(cap, 0.0f) {}

    void reset() {
        read_pos = 0;
        write_pos = 0;
        count = 0;
    }

    void write(const float* data, size_t n) {
        size_t cap = buf.size();
        for (size_t i = 0; i < n; i++) {
            if (count == cap) {
                read_pos = (read_pos + 1) % cap;
                count--;
            }
            buf[write_pos] = data[i];
            write_pos = (write_pos + 1) % cap;
            count++;
        }
    }

    void pad_zeros(size_t n) {
        size_t cap = buf.size();
        for (size_t i = 0; i < n; i++) {
            if (count == cap) {
                read_pos = (read_pos + 1) % cap;
                count--;
            }
            buf[write_pos] = 0.0f;
            write_pos = (write_pos + 1) % cap;
            count++;
        }
    }

    size_t read(float* out, size_t n) {
        size_t cap = buf.size();
        size_t take = std::min(n, count);
        for (size_t i = 0; i < take; i++) {
            out[i] = buf[read_pos];
            read_pos = (read_pos + 1) % cap;
            count--;
        }
        return take;
    }

    void discard(size_t n) {
        size_t cap = buf.size();
        size_t take = std::min(n, count);
        read_pos = (read_pos + take) % cap;
        count -= take;
    }
};

struct LinearResampler {
    double pos = 0.0;
    float last_l = 0.0f;
    float last_r = 0.0f;
    bool initialized = false;

    void reset() {
        pos = 0.0;
        last_l = 0.0f;
        last_r = 0.0f;
        initialized = false;
    }

    size_t process(const float* in, size_t in_len, uint32_t in_sr, float* out, size_t out_cap, uint32_t out_sr) {
        size_t in_frames = in_len / 2;
        if (in_frames == 0 || in_sr == 0 || out_sr == 0) return 0;
        if (in_sr == out_sr) {
            size_t take = std::min(in_len, out_cap) & ~(size_t)1;
            memcpy(out, in, take * sizeof(float));
            return take;
        }
        if (!initialized) {
            last_l = in[0];
            last_r = in[1];
            initialized = true;
        }
        double step = (double)in_sr / (double)out_sr;
        size_t out_idx = 0;
        while (out_idx + 1 < out_cap) {
            int64_t idx = (int64_t)std::floor(pos);
            if (idx >= (int64_t)in_frames) break;
            float frac = (float)(pos - (double)idx);
            float l0, r0, l1, r1;
            if (idx < 0) {
                l0 = last_l;
                r0 = last_r;
                l1 = in[0];
                r1 = in[1];
            } else {
                l0 = in[(size_t)idx * 2];
                r0 = in[(size_t)idx * 2 + 1];
                if ((size_t)idx + 1 < in_frames) {
                    l1 = in[((size_t)idx + 1) * 2];
                    r1 = in[((size_t)idx + 1) * 2 + 1];
                } else {
                    break;
                }
            }
            out[out_idx++] = l0 + (l1 - l0) * frac;
            out[out_idx++] = r0 + (r1 - r0) * frac;
            pos += step;
        }
        pos -= (double)in_frames;
        if (pos < -1.0) pos = -1.0;
        last_l = in[(in_frames - 1) * 2];
        last_r = in[(in_frames - 1) * 2 + 1];
        return out_idx;
    }
};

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
    if (GetWindowTextW(hwnd, title, 256) <= 0) return TRUE;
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

static float get_device_peak(EDataFlow flow, const std::wstring& dev_id) {
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) {
        return 0.0f;
    }
    IMMDevice* dev = nullptr;
    HRESULT hr = dev_id.empty()
        ? en->GetDefaultAudioEndpoint(flow, eConsole, &dev)
        : en->GetDevice(dev_id.c_str(), &dev);
    en->Release();
    if (FAILED(hr) || !dev) return 0.0f;
    IAudioMeterInformation* meter = nullptr;
    float peak = 0.0f;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, (void**)&meter)) && meter) {
        meter->GetPeakValue(&peak);
        meter->Release();
    }
    dev->Release();
    return clamp_v(peak, 0.0f, 1.0f);
}

static bool inject_hook_dll(DWORD pid, const char* dll_path) {
    if (pid == 0 || !dll_path || !*dll_path) return false;
    DWORD access = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ;
    HANDLE hp = OpenProcess(access, FALSE, pid);
    if (!hp) return false;
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    FARPROC load_lib = k32 ? GetProcAddress(k32, "LoadLibraryA") : nullptr;
    if (!load_lib) { CloseHandle(hp); return false; }
    size_t len = strlen(dll_path) + 1;
    void* remote = VirtualAllocEx(hp, nullptr, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { CloseHandle(hp); return false; }
    SIZE_T written = 0;
    bool ok = WriteProcessMemory(hp, remote, dll_path, len, &written) && written >= len;
    if (ok) {
        HANDLE th = CreateRemoteThread(hp, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(load_lib), remote, 0, nullptr);
        if (th) {
            ok = (WaitForSingleObject(th, 3000) == WAIT_OBJECT_0);
            CloseHandle(th);
        } else {
            ok = false;
        }
    }
    VirtualFreeEx(hp, remote, 0, MEM_RELEASE);
    CloseHandle(hp);
    return ok;
}

static bool window_uses_opengl(HWND hwnd) {
    if (!hwnd) return false;
    HDC hdc = GetDC(hwnd);
    if (!hdc) return false;
    int pf = GetPixelFormat(hdc);
    bool gl = false;
    if (pf > 0) {
        PIXELFORMATDESCRIPTOR pfd = {};
        if (DescribePixelFormat(hdc, pf, sizeof(pfd), &pfd) > 0) {
            gl = (pfd.dwFlags & PFD_SUPPORT_OPENGL) != 0;
        }
    }
    ReleaseDC(hwnd, hdc);
    return gl;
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
        HRESULT hr = D3D11CreateDevice(chosen_adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, &fl, &context);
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

struct GameCapture {
    HANDLE map_handle = nullptr;
    LifeScreenHookIpc* ipc = nullptr;
    HANDLE frame_event = nullptr;
    ID3D11Texture2D* shared_tex = nullptr;
    uint64_t current_handle = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    bool ok = false;

    bool init(DWORD pid, ID3D11Device* device, uint32_t timeout_ms) {
        if (pid == 0 || !device) return false;
        char map_name[128];
        char ev_name[128];
        snprintf(map_name, sizeof(map_name), "%s%u", LIFESCREEN_IPC_MAP_PREFIX, (unsigned int)pid);
        snprintf(ev_name, sizeof(ev_name), "%s%u", LIFESCREEN_IPC_EVENT_PREFIX, (unsigned int)pid);

        map_handle = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, map_name);
        if (!map_handle) {
            char exe_path[MAX_PATH] = {0};
            GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
            char* slash = strrchr(exe_path, '\\');
            std::string dll_path = "lifescreen_hook64.dll";
            if (slash) {
                slash[1] = '\0';
                dll_path = std::string(exe_path) + "lifescreen_hook64.dll";
            }
            if (!inject_hook_dll(pid, dll_path.c_str())) {
                return false;
            }
            Sleep(200);
            map_handle = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, map_name);
        }
        if (!map_handle) return false;
        ipc = reinterpret_cast<LifeScreenHookIpc*>(MapViewOfFile(map_handle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(LifeScreenHookIpc)));
        if (!ipc) { destroy(); return false; }
        frame_event = OpenEventA(SYNCHRONIZE, FALSE, ev_name);
        if (!frame_event) { destroy(); return false; }
        ipc->recording = true;

        uint64_t start_ms = qpc_now_ns() / 1000000ULL;
        while (!(ipc->shared_handle != 0 && ipc->active)) {
            if ((qpc_now_ns() / 1000000ULL) - start_ms >= timeout_ms) {
                destroy();
                return false;
            }
            Sleep(10);
        }
        if (!reopen_shared(device)) {
            destroy();
            return false;
        }
        ok = true;
        return true;
    }

    bool reopen_shared(ID3D11Device* device) {
        if (!ipc || ipc->shared_handle == 0 || !device) return false;
        if (shared_tex) { shared_tex->Release(); shared_tex = nullptr; }
        HANDLE sh = reinterpret_cast<HANDLE>((uintptr_t)ipc->shared_handle);
        if (FAILED(device->OpenSharedResource(sh, __uuidof(ID3D11Texture2D), (void**)&shared_tex)) || !shared_tex) {
            return false;
        }
        current_handle = ipc->shared_handle;
        width = ipc->width;
        height = ipc->height;
        return (width > 0 && height > 0);
    }

    ID3D11Texture2D* acquire(ID3D11Device* device, uint32_t timeout_ms) {
        if (!ok || !frame_event || !ipc) return nullptr;
        if (WaitForSingleObject(frame_event, timeout_ms) != WAIT_OBJECT_0) return nullptr;
        if (!ipc->active || ipc->shared_handle == 0) return nullptr;
        if (ipc->shared_handle != current_handle) {
            if (!reopen_shared(device)) return nullptr;
        }
        if (shared_tex && ipc->width > 0 && ipc->height > 0 && (ipc->width != width || ipc->height != height)) {
            D3D11_TEXTURE2D_DESC td = {};
            shared_tex->GetDesc(&td);
            if (td.Width != ipc->width || td.Height != ipc->height) {
                if (!reopen_shared(device)) return nullptr;
            } else {
                width = ipc->width;
                height = ipc->height;
            }
        }
        return shared_tex;
    }

    void destroy() {
        ok = false;
        if (ipc) {
            ipc->recording = false;
            UnmapViewOfFile(ipc);
            ipc = nullptr;
        }
        if (map_handle) { CloseHandle(map_handle); map_handle = nullptr; }
        if (frame_event) { CloseHandle(frame_event); frame_event = nullptr; }
        if (shared_tex) { shared_tex->Release(); shared_tex = nullptr; }
        current_handle = 0;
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
    bool device_lost = false;
    bool ok = false;

    bool init(EDataFlow flow, bool loopback, const std::wstring& dev_id) {
        device_lost = false;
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

    uint32_t read_stereo_f32(float* out, uint32_t max_floats, float* out_peak) {
        if (!ok || !cap) return 0;
        uint32_t written = 0;
        float peak = 0.0f;
        UINT32 pkt_len = 0;
        HRESULT phr = cap->GetNextPacketSize(&pkt_len);
        if (phr == AUDCLNT_E_DEVICE_INVALIDATED || phr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
            device_lost = true;
            return 0;
        }
        while (SUCCEEDED(phr) && pkt_len > 0) {
            if (written + 2 >= max_floats) break;
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            HRESULT ghr = cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (ghr == AUDCLNT_E_DEVICE_INVALIDATED || ghr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
                device_lost = true;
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

struct AudioCfgSnapshot {
    bool sys1_en = true;
    bool sys2_en = false;
    bool mic1_en = true;
    bool mic2_en = false;
    float sys1_vol = 1.0f;
    float sys2_vol = 1.0f;
    float mic1_vol = 1.0f;
    float mic2_vol = 1.0f;
    bool separate_tracks = false;
    bool save_separate_wav = false;
    bool mic_ns = false;
    uint32_t mic_ns_mode = 0;
    float mic_ns_strength = 0.65f;
    bool mic_comp = false;
    float mic_comp_amt = 0.5f;
    float mic_gain_db = 0.0f;
    int sys_audio_mode = 0;
    uint32_t sys_target_pid = 0;
    bool sys_clarity = false;
    bool sys_comp = false;
    float sys_comp_amt = 0.5f;
    float sys_gain_db = 0.0f;
    std::wstring sys1_id;
    std::wstring sys2_id;
    std::wstring mic1_id;
    std::wstring mic2_id;
};

struct QueuedFrame {
    ID3D11Texture2D* tex = nullptr;
    uint64_t pts_ns = 0;
    bool is_repeat = false;
};

struct FrameRing {
    QueuedFrame slots[FRAME_RING_CAP];
    std::atomic<size_t> head{0};
    std::atomic<size_t> tail{0};

    void reset() {
        head.store(0, std::memory_order_relaxed);
        tail.store(0, std::memory_order_relaxed);
    }

    size_t available() const {
        return head.load(std::memory_order_acquire) - tail.load(std::memory_order_acquire);
    }

    bool try_push(const QueuedFrame& f) {
        size_t h = head.load(std::memory_order_relaxed);
        size_t t = tail.load(std::memory_order_acquire);
        if (h - t >= FRAME_RING_CAP) return false;
        slots[h % FRAME_RING_CAP] = f;
        head.store(h + 1, std::memory_order_release);
        return true;
    }

    bool try_pop(QueuedFrame& out) {
        size_t t = tail.load(std::memory_order_relaxed);
        size_t h = head.load(std::memory_order_acquire);
        if (t == h) return false;
        out = slots[t % FRAME_RING_CAP];
        tail.store(t + 1, std::memory_order_release);
        return true;
    }
};

struct BloodPipeline {
    std::atomic<bool> running{false};
    std::atomic<bool> capture_active{false};
    std::atomic<bool> encoder_active{false};
    std::atomic<bool> audio_active{false};
    std::atomic<bool> audio_ready{false};
    std::atomic<bool> clock_started{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> stream_live{false};
    std::atomic<uint64_t> captured_frames{0};
    std::atomic<uint64_t> encoded_frames{0};
    std::atomic<uint64_t> dropped_frames{0};
    std::atomic<uint64_t> file_bytes{0};
    std::atomic<uint64_t> duration_ns{0};
    std::atomic<uint64_t> pause_offset_ns{0};
    std::atomic<uint64_t> pause_begin_ns{0};
    std::atomic<float> sys_peak{0.0f};
    std::atomic<float> sys_peak2{0.0f};
    std::atomic<float> mic_peak{0.0f};
    std::atomic<float> mic_peak2{0.0f};

    std::mutex cfg_mutex;
    AudioCfgSnapshot audio_cfg;
    DWORD active_target_pid = 0;

    std::thread cap_thread;
    std::thread enc_thread;
    std::thread aud_thread;
    std::mutex mux_mutex;
    HANDLE frame_ready_event = nullptr;
    FrameRing ring;

    DxgiCapture dxgi;
    GameCapture game_cap;
    WgcCapture* wgc = nullptr;
    ID3D11Texture2D* wgc_tex = nullptr;
    VideoEncoderContext* enc = nullptr;
    MuxerContext* mux = nullptr;
    MuxerContext* stream_mux = nullptr;
    WavWriter wav_out;
    bool wav_active = false;
    uint64_t master_start_ns = 0;

    void update_live_audio_cfg(const UiState& st) {
        std::lock_guard<std::mutex> lk(cfg_mutex);
        audio_cfg.sys1_vol = st.system_volume;
        audio_cfg.sys2_vol = st.system_volume2;
        audio_cfg.mic1_vol = st.mic_volume;
        audio_cfg.mic2_vol = st.mic_volume2;
        audio_cfg.mic_ns = st.mic_noise_suppression;
        audio_cfg.mic_ns_mode = (uint32_t)std::max(0, st.mic_ns_mode);
        audio_cfg.mic_ns_strength = st.mic_ns_strength;
        audio_cfg.mic_comp = st.mic_compressor;
        audio_cfg.mic_comp_amt = st.mic_comp_amount;
        audio_cfg.mic_gain_db = st.mic_gain_db;
        audio_cfg.sys_clarity = st.sys_clarity_filter;
        audio_cfg.sys_comp = st.sys_compressor;
        audio_cfg.sys_comp_amt = st.sys_comp_amount;
        audio_cfg.sys_gain_db = st.sys_gain_db;
    }

    uint64_t media_elapsed_ns(uint64_t now_ns) const {
        uint64_t begin = pause_begin_ns.load(std::memory_order_acquire);
        uint64_t ref_ns = (begin != 0) ? begin : now_ns;
        uint64_t base = (ref_ns > master_start_ns) ? (ref_ns - master_start_ns) : 0;
        uint64_t off = pause_offset_ns.load(std::memory_order_acquire);
        return (base > off) ? (base - off) : 0;
    }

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

    bool start(
        const UiState& st,
        const std::string& out_path,
        HWND target_hwnd,
        const std::vector<AudioDevEntry>& out_devs,
        const std::vector<AudioDevEntry>& in_devs
    ) {
        if (running.load()) return false;
        captured_frames = 0;
        encoded_frames = 0;
        dropped_frames = 0;
        file_bytes = 0;
        duration_ns = 0;
        pause_offset_ns = 0;
        pause_begin_ns = 0;
        paused = false;
        stream_live = false;
        sys_peak = 0.0f;
        sys_peak2 = 0.0f;
        mic_peak = 0.0f;
        mic_peak2 = 0.0f;
        ring.reset();

        active_target_pid = 0;
        if (target_hwnd) {
            GetWindowThreadProcessId(target_hwnd, &active_target_pid);
        }

        if (!dxgi.init((uint32_t)std::max(0, st.selected_monitor))) {
            return false;
        }
        uint32_t cap_w = dxgi.width;
        uint32_t cap_h = dxgi.height;

        if (st.capture_type == 2 && active_target_pid != 0) {
            if (game_cap.init(active_target_pid, dxgi.device, 2500)) {
                cap_w = game_cap.width;
                cap_h = game_cap.height;
            }
        }

        if (!game_cap.ok && st.capture_type != 0 && target_hwnd && wgc_is_supported()) {
            bool is_gl = window_uses_opengl(target_hwnd);
            WgcConfig wc = { 0, 0, st.capture_cursor, !is_gl };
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
        ec.capture_cursor = st.capture_cursor && (wgc == nullptr) && !game_cap.ok;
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

        uint32_t audio_source_count =
            (st.record_system_audio ? 1u : 0u) +
            (st.record_system_audio2 ? 1u : 0u) +
            (st.record_microphone ? 1u : 0u) +
            (st.record_microphone2 ? 1u : 0u);
        bool has_audio = (audio_source_count > 0);
        uint32_t indiv_tracks = st.separate_audio_tracks ? audio_source_count : 0u;
        MuxerAudioStreamConfig ac = { MIX_SAMPLE_RATE, 2, 192, indiv_tracks };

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
            uint32_t abr = (st.stream_bitrate_kbps > 0) ? 160u : 128u;
            stream_mux = ffmpeg_muxer_create_stream(url.c_str(), enc, abr);
            if (stream_mux) {
                stream_live.store(true, std::memory_order_release);
            } else if (!mux) {
                cleanup();
                return false;
            }
        }

        wav_active = false;
        if (st.save_separate_audio_file) {
            size_t dot = out_path.find_last_of('.');
            std::string stem = (dot != std::string::npos) ? out_path.substr(0, dot) : out_path;
            std::string wav_path = stem + "_system.wav";
            if (wav_out.create(wav_path.c_str(), MIX_SAMPLE_RATE, 2)) {
                wav_active = true;
            }
        }

        {
            std::lock_guard<std::mutex> lk(cfg_mutex);
            audio_cfg.sys1_en = st.record_system_audio;
            audio_cfg.sys2_en = st.record_system_audio2;
            audio_cfg.mic1_en = st.record_microphone;
            audio_cfg.mic2_en = st.record_microphone2;
            audio_cfg.sys1_vol = st.system_volume;
            audio_cfg.sys2_vol = st.system_volume2;
            audio_cfg.mic1_vol = st.mic_volume;
            audio_cfg.mic2_vol = st.mic_volume2;
            audio_cfg.separate_tracks = st.separate_audio_tracks;
            audio_cfg.save_separate_wav = wav_active;
            audio_cfg.mic_ns = st.mic_noise_suppression;
            audio_cfg.mic_ns_mode = (uint32_t)std::max(0, st.mic_ns_mode);
            audio_cfg.mic_ns_strength = st.mic_ns_strength;
            audio_cfg.mic_comp = st.mic_compressor;
            audio_cfg.mic_comp_amt = st.mic_comp_amount;
            audio_cfg.mic_gain_db = st.mic_gain_db;
            audio_cfg.sys_audio_mode = st.sys_audio_mode;
            audio_cfg.sys_target_pid = st.sys_target_pid;
            audio_cfg.sys_clarity = st.sys_clarity_filter;
            audio_cfg.sys_comp = st.sys_compressor;
            audio_cfg.sys_comp_amt = st.sys_comp_amount;
            audio_cfg.sys_gain_db = st.sys_gain_db;
            audio_cfg.sys1_id = (st.selected_audio_output > 0 && (size_t)(st.selected_audio_output - 1) < out_devs.size()) ? out_devs[st.selected_audio_output - 1].id : L"";
            audio_cfg.sys2_id = (st.selected_audio_output2 > 0 && (size_t)(st.selected_audio_output2 - 1) < out_devs.size()) ? out_devs[st.selected_audio_output2 - 1].id : L"";
            audio_cfg.mic1_id = (st.selected_audio_input > 0 && (size_t)(st.selected_audio_input - 1) < in_devs.size()) ? in_devs[st.selected_audio_input - 1].id : L"";
            audio_cfg.mic2_id = (st.selected_audio_input2 > 0 && (size_t)(st.selected_audio_input2 - 1) < in_devs.size()) ? in_devs[st.selected_audio_input2 - 1].id : L"";
        }

        frame_ready_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        timeBeginPeriod(1);
        audio_ready.store(false, std::memory_order_release);
        clock_started.store(false, std::memory_order_release);
        master_start_ns = qpc_now_ns();
        running.store(true, std::memory_order_release);
        capture_active.store(true, std::memory_order_release);
        encoder_active.store(true, std::memory_order_release);
        audio_active.store(true, std::memory_order_release);

        uint32_t target_fps = ec.fps;
        bool low_end = st.low_end_mode;

        cap_thread = std::thread([this, target_fps, low_end, cap_w, cap_h]() {
            HANDLE mmcss = enter_mmcss("Games");
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            HDESK desk = OpenInputDesktop(0, FALSE, 0x01FF);
            if (desk) SetThreadDesktop(desk);

            uint64_t safe_fps = (target_fps > 0) ? target_fps : 60;
            uint64_t interval_ns = 1000000000ULL / safe_fps;
            uint64_t frame_idx = 0;
            ID3D11Texture2D* last_tex = nullptr;
            uint32_t cur_w = cap_w;
            uint32_t cur_h = cap_h;

            for (int w = 0; w < 10 && capture_active.load(std::memory_order_acquire); w++) {
                ID3D11Texture2D* t = nullptr;
                if (game_cap.ok) {
                    t = game_cap.acquire(dxgi.device, 5);
                    if (t) { cur_w = game_cap.width; cur_h = game_cap.height; }
                } else if (wgc && wgc_tex) {
                    uint32_t ww = cur_w, wh = cur_h;
                    if (wgc_capture_acquire_frame(wgc, wgc_tex, 5, &ww, &wh)) {
                        t = wgc_tex;
                        cur_w = ww;
                        cur_h = wh;
                    }
                } else {
                    t = dxgi.acquire(5);
                }
                if (t) { last_tex = t; break; }
                Sleep(5);
            }

            for (int wa = 0; wa < 300 && !audio_ready.load(std::memory_order_acquire) && capture_active.load(std::memory_order_acquire); wa++) {
                Sleep(1);
            }

            master_start_ns = qpc_now_ns();
            clock_started.store(true, std::memory_order_release);
            uint64_t next_target = master_start_ns + interval_ns;

            if (last_tex) {
                captured_frames.fetch_add(1, std::memory_order_relaxed);
                QueuedFrame f0 = { last_tex, 0, false };
                if (ring.try_push(f0) && frame_ready_event) SetEvent(frame_ready_event);
                frame_idx = 1;
            }

            while (capture_active.load(std::memory_order_acquire)) {
                if (paused.load(std::memory_order_relaxed)) {
                    if (pause_begin_ns.load(std::memory_order_acquire) == 0) {
                        pause_begin_ns.store(qpc_now_ns(), std::memory_order_release);
                    }
                    Sleep(5);
                    continue;
                }
                uint64_t paused_at = pause_begin_ns.load(std::memory_order_acquire);
                if (paused_at != 0) {
                    uint64_t rn = qpc_now_ns();
                    if (rn > paused_at) pause_offset_ns.fetch_add(rn - paused_at, std::memory_order_acq_rel);
                    pause_begin_ns.store(0, std::memory_order_release);
                    next_target = rn + interval_ns;
                }

                sleep_precise_until(next_target);
                uint64_t now_ns = qpc_now_ns();
                uint64_t media_ns = media_elapsed_ns(now_ns);
                duration_ns.store(media_ns, std::memory_order_relaxed);
                uint64_t slot = blood_calc_frame_slot(media_ns, interval_ns, frame_idx);
                uint64_t grid_pts = slot * interval_ns;

                ID3D11Texture2D* tex = nullptr;
                if (game_cap.ok) {
                    tex = game_cap.acquire(dxgi.device, 1);
                    if (tex) { cur_w = game_cap.width; cur_h = game_cap.height; }
                } else if (wgc && wgc_tex) {
                    uint32_t ww = cur_w, wh = cur_h;
                    if (wgc_capture_acquire_frame(wgc, wgc_tex, 1, &ww, &wh)) {
                        tex = wgc_tex;
                        cur_w = ww;
                        cur_h = wh;
                    }
                } else {
                    tex = dxgi.acquire(1);
                }

                if (tex) {
                    last_tex = tex;
                    captured_frames.fetch_add(1, std::memory_order_relaxed);
                    if (imgui_camera_is_enabled()) {
                        imgui_camera_composite_d3d11(tex, (int)cur_w, (int)cur_h);
                    }
                    if (!low_end && (slot % 2 == 0) && imgui_is_preview_enabled()) {
                        imgui_update_preview_d3d11(tex, (int)cur_w, (int)cur_h);
                    }
                    while (ring.available() >= 5) {
                        QueuedFrame drop;
                        ring.try_pop(drop);
                        dropped_frames.fetch_add(1, std::memory_order_relaxed);
                    }
                    QueuedFrame qf = { tex, grid_pts, false };
                    if (!ring.try_push(qf)) {
                        dropped_frames.fetch_add(1, std::memory_order_relaxed);
                    } else if (frame_ready_event) {
                        SetEvent(frame_ready_event);
                    }
                    frame_idx = slot + 1;
                } else if (last_tex && ring.available() < 2) {
                    captured_frames.fetch_add(1, std::memory_order_relaxed);
                    QueuedFrame rf = { last_tex, grid_pts, true };
                    if (!ring.try_push(rf)) {
                        dropped_frames.fetch_add(1, std::memory_order_relaxed);
                    } else if (frame_ready_event) {
                        SetEvent(frame_ready_event);
                    }
                    frame_idx = slot + 1;
                }

                next_target += interval_ns;
                if (now_ns > next_target + interval_ns * 2) next_target = now_ns + interval_ns;
            }

            if (desk) CloseDesktop(desk);
            leave_mmcss(mmcss);
        });

        enc_thread = std::thread([this]() {
            HANDLE mmcss = enter_mmcss("Pro Audio");
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            while (encoder_active.load(std::memory_order_acquire) || ring.available() > 0) {
                QueuedFrame qf;
                if (ring.try_pop(qf)) {
                    if (enc) {
                        if (qf.is_repeat) {
                            ffmpeg_encoder_repeat_last_frame(enc, (int64_t)qf.pts_ns);
                        } else if (qf.tex) {
                            ffmpeg_encoder_send_d3d11_texture(enc, qf.tex, (int64_t)qf.pts_ns);
                        }
                    }
                } else if (frame_ready_event) {
                    WaitForSingleObject(frame_ready_event, 5);
                } else {
                    Sleep(1);
                }
            }
            if (enc) ffmpeg_encoder_flush(enc);
            leave_mmcss(mmcss);
        });

        aud_thread = std::thread([this]() {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            HANDLE mmcss = enter_mmcss("Pro Audio");
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

            AudioCfgSnapshot cfg;
            {
                std::lock_guard<std::mutex> lk(cfg_mutex);
                cfg = audio_cfg;
            }

            struct AudioSource {
                bool enabled = false;
                bool is_mic = false;
                int track = -1;
                std::wstring dev_id;
                float volume = 1.0f;
                bool use_proc = false;
                DWORD proc_pid = 0;
                bool proc_exclude = false;
                void* proc_cap = nullptr;
                WasapiCap cap;
                BloodVoiceState mic_dsp;
                BloodSystemState sys_dsp;
                LinearResampler resampler;
                StereoFifo fifo{65536};
                std::vector<float> buf{std::vector<float>(4096, 0.0f)};
                std::vector<float> resamp_buf{std::vector<float>(8192, 0.0f)};
                float peak = 0.0f;
                uint64_t next_retry_ns = 0;
            };

            AudioSource sources[MAX_AUDIO_SOURCES];
            for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                blood_dsp_voice_init(&sources[i].mic_dsp, 48000.0f);
                blood_dsp_sys_init(&sources[i].sys_dsp, 48000.0f);
            }
            sources[0].enabled = cfg.sys1_en; sources[0].is_mic = false; sources[0].dev_id = cfg.sys1_id; sources[0].volume = cfg.sys1_vol;
            sources[1].enabled = cfg.sys2_en; sources[1].is_mic = false; sources[1].dev_id = cfg.sys2_id; sources[1].volume = cfg.sys2_vol;
            sources[2].enabled = cfg.mic1_en; sources[2].is_mic = true;  sources[2].dev_id = cfg.mic1_id; sources[2].volume = cfg.mic1_vol;
            sources[3].enabled = cfg.mic2_en; sources[3].is_mic = true;  sources[3].dev_id = cfg.mic2_id; sources[3].volume = cfg.mic2_vol;

            int next_track = 1;
            for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                if (sources[i].enabled && cfg.separate_tracks) {
                    sources[i].track = next_track++;
                }
            }

            for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                AudioSource& s = sources[i];
                if (!s.enabled) continue;
                if (i == 0 && !s.is_mic && (cfg.sys_audio_mode == 1 || cfg.sys_audio_mode == 2)) {
                    DWORD chosen_pid = (cfg.sys_target_pid != 0) ? cfg.sys_target_pid : active_target_pid;
                    if (chosen_pid != 0) {
                        bool excl = (cfg.sys_audio_mode == 2);
                        void* ph = process_audio_open(chosen_pid, excl);
                        if (ph) {
                            s.proc_cap = ph;
                            s.use_proc = true;
                            s.proc_pid = chosen_pid;
                            s.proc_exclude = excl;
                            blood_dsp_sys_configure(&s.sys_dsp, (float)MIX_SAMPLE_RATE, cfg.sys_clarity, cfg.sys_comp, cfg.sys_comp_amt, cfg.sys_gain_db, s.volume);
                            continue;
                        }
                    }
                }
                bool ok = s.is_mic
                    ? s.cap.init(eCapture, false, s.dev_id)
                    : s.cap.init(eRender, true, s.dev_id);
                if (ok) {
                    if (s.is_mic) {
                        blood_dsp_voice_configure(&s.mic_dsp, (float)s.cap.sample_rate, cfg.mic_ns, cfg.mic_ns_mode, cfg.mic_ns_strength, cfg.mic_comp, cfg.mic_comp_amt, cfg.mic_gain_db, s.volume);
                    } else {
                        blood_dsp_sys_configure(&s.sys_dsp, (float)s.cap.sample_rate, cfg.sys_clarity, cfg.sys_comp, cfg.sys_comp_amt, cfg.sys_gain_db, s.volume);
                    }
                } else {
                    s.enabled = false;
                    s.track = -1;
                }
            }

            for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                AudioSource& s = sources[i];
                if (s.proc_cap) {
                    while (process_audio_read(s.proc_cap, s.buf.data(), (uint32_t)s.buf.size(), &s.peak) > 0) {}
                } else if (s.cap.ok) {
                    while (s.cap.read_stereo_f32(s.buf.data(), (uint32_t)s.buf.size(), &s.peak) > 0) {}
                }
            }

            audio_ready.store(true, std::memory_order_release);
            while (!clock_started.load(std::memory_order_acquire) && audio_active.load(std::memory_order_acquire)) {
                Sleep(1);
            }

            uint64_t total_frames_written = 0;
            std::vector<float> chunk_src[MAX_AUDIO_SOURCES];
            for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) chunk_src[i].assign(2048, 0.0f);
            std::vector<float> chunk_mix(2048, 0.0f), chunk_sys(2048, 0.0f), chunk_mic(2048, 0.0f);

            AudioCfgSnapshot prev_cfg = cfg;
            while (audio_active.load(std::memory_order_acquire)) {
                bool did_read = false;
                if (paused.load(std::memory_order_relaxed) || pause_begin_ns.load(std::memory_order_acquire) != 0) {
                    for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                        AudioSource& s = sources[i];
                        if (!s.enabled) continue;
                        if (s.proc_cap) {
                            while (process_audio_read(s.proc_cap, s.buf.data(), (uint32_t)s.buf.size(), &s.peak) > 0) {}
                        } else if (s.cap.ok) {
                            while (s.cap.read_stereo_f32(s.buf.data(), (uint32_t)s.buf.size(), &s.peak) > 0) {}
                        }
                        s.fifo.reset();
                        s.resampler.reset();
                    }
                    sys_peak.store(0.0f, std::memory_order_relaxed);
                    sys_peak2.store(0.0f, std::memory_order_relaxed);
                    mic_peak.store(0.0f, std::memory_order_relaxed);
                    mic_peak2.store(0.0f, std::memory_order_relaxed);
                    Sleep(5);
                    continue;
                }

                uint64_t now_ns = qpc_now_ns();
                uint64_t elapsed_ns = media_elapsed_ns(now_ns);
                uint64_t expected_frames = blood_calc_expected_frames(elapsed_ns, MIX_SAMPLE_RATE);
                uint64_t max_allowed_frames = expected_frames + AUDIO_LEAD_LIMIT_FRAMES;

                AudioCfgSnapshot cur;
                {
                    std::lock_guard<std::mutex> lk(cfg_mutex);
                    cur = audio_cfg;
                }
                bool dsp_changed =
                    (cur.mic_ns != prev_cfg.mic_ns) ||
                    (cur.mic_ns_mode != prev_cfg.mic_ns_mode) ||
                    (cur.mic_ns_strength != prev_cfg.mic_ns_strength) ||
                    (cur.mic_comp != prev_cfg.mic_comp) ||
                    (cur.mic_comp_amt != prev_cfg.mic_comp_amt) ||
                    (cur.mic_gain_db != prev_cfg.mic_gain_db) ||
                    (cur.mic1_vol != prev_cfg.mic1_vol) ||
                    (cur.mic2_vol != prev_cfg.mic2_vol) ||
                    (cur.sys_clarity != prev_cfg.sys_clarity) ||
                    (cur.sys_comp != prev_cfg.sys_comp) ||
                    (cur.sys_comp_amt != prev_cfg.sys_comp_amt) ||
                    (cur.sys_gain_db != prev_cfg.sys_gain_db) ||
                    (cur.sys1_vol != prev_cfg.sys1_vol) ||
                    (cur.sys2_vol != prev_cfg.sys2_vol);
                if (dsp_changed) prev_cfg = cur;

                sources[0].volume = cur.sys1_vol;
                sources[1].volume = cur.sys2_vol;
                sources[2].volume = cur.mic1_vol;
                sources[3].volume = cur.mic2_vol;

                float sp1 = 0.0f, sp2 = 0.0f, mp1 = 0.0f, mp2 = 0.0f;
                for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                    AudioSource& s = sources[i];
                    if (!s.enabled) continue;
                    uint32_t raw_n = 0;
                    uint32_t src_sr = MIX_SAMPLE_RATE;
                    if (s.proc_cap) {
                        raw_n = process_audio_read(s.proc_cap, s.buf.data(), (uint32_t)s.buf.size(), &s.peak);
                        if (process_audio_is_lost(s.proc_cap)) {
                            process_audio_close(s.proc_cap);
                            s.proc_cap = nullptr;
                            s.next_retry_ns = now_ns + 1000000000ULL;
                        }
                    } else if (s.cap.ok) {
                        raw_n = s.cap.read_stereo_f32(s.buf.data(), (uint32_t)s.buf.size(), &s.peak);
                        src_sr = s.cap.sample_rate;
                        if (s.cap.device_lost) {
                            s.cap.destroy();
                            s.next_retry_ns = now_ns + 1000000000ULL;
                        }
                    } else if (now_ns >= s.next_retry_ns) {
                        s.next_retry_ns = now_ns + 1000000000ULL;
                        if (s.use_proc && s.proc_pid != 0) {
                            s.proc_cap = process_audio_open(s.proc_pid, s.proc_exclude);
                            s.resampler.reset();
                        } else {
                            bool ok = s.is_mic
                                ? s.cap.init(eCapture, false, s.dev_id)
                                : s.cap.init(eRender, true, s.dev_id);
                            if (ok) {
                                s.resampler.reset();
                                if (s.is_mic) {
                                    blood_dsp_voice_configure(&s.mic_dsp, (float)s.cap.sample_rate, cur.mic_ns, cur.mic_ns_mode, cur.mic_ns_strength, cur.mic_comp, cur.mic_comp_amt, cur.mic_gain_db, s.volume);
                                } else {
                                    blood_dsp_sys_configure(&s.sys_dsp, (float)s.cap.sample_rate, cur.sys_clarity, cur.sys_comp, cur.sys_comp_amt, cur.sys_gain_db, s.volume);
                                }
                            }
                        }
                        continue;
                    } else {
                        continue;
                    }

                    if (raw_n == 0) continue;
                    did_read = true;

                    if (s.is_mic) {
                        if (dsp_changed) {
                            blood_dsp_voice_configure(&s.mic_dsp, (float)src_sr, cur.mic_ns, cur.mic_ns_mode, cur.mic_ns_strength, cur.mic_comp, cur.mic_comp_amt, cur.mic_gain_db, s.volume);
                        }
                        blood_dsp_voice_process(&s.mic_dsp, s.buf.data(), (size_t)raw_n, 2);
                    } else {
                        if (dsp_changed) {
                            blood_dsp_sys_configure(&s.sys_dsp, (float)src_sr, cur.sys_clarity, cur.sys_comp, cur.sys_comp_amt, cur.sys_gain_db, s.volume);
                        }
                        blood_dsp_sys_process(&s.sys_dsp, s.buf.data(), (size_t)raw_n, 2);
                    }

                    if (src_sr != MIX_SAMPLE_RATE) {
                        size_t conv = s.resampler.process(s.buf.data(), raw_n, src_sr, s.resamp_buf.data(), s.resamp_buf.size(), MIX_SAMPLE_RATE);
                        s.fifo.write(s.resamp_buf.data(), conv);
                    } else {
                        s.fifo.write(s.buf.data(), raw_n);
                    }

                    float scaled_p = std::min(1.0f, s.peak * s.volume);
                    if (i == 0) sp1 = scaled_p;
                    else if (i == 1) sp2 = scaled_p;
                    else if (i == 2) mp1 = scaled_p;
                    else if (i == 3) mp2 = scaled_p;
                }

                sys_peak.store(sp1, std::memory_order_relaxed);
                sys_peak2.store(sp2, std::memory_order_relaxed);
                mic_peak.store(mp1, std::memory_order_relaxed);
                mic_peak2.store(mp2, std::memory_order_relaxed);

                size_t max_count = 0;
                bool any_enabled = false;
                for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                    if (!sources[i].enabled) continue;
                    any_enabled = true;
                    if (sources[i].fifo.count > max_count) max_count = sources[i].fifo.count;
                }
                if (any_enabled && expected_frames > total_frames_written + AUDIO_GAP_FILL_FRAMES) {
                    size_t deficit = (size_t)std::min<uint64_t>((expected_frames - total_frames_written) * 2, 8192);
                    for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                        if (!sources[i].enabled) continue;
                        if (sources[i].fifo.count < deficit) sources[i].fifo.pad_zeros(deficit - sources[i].fifo.count);
                        if (sources[i].fifo.count > max_count) max_count = sources[i].fifo.count;
                    }
                }
                for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                    if (!sources[i].enabled) continue;
                    if (max_count > sources[i].fifo.count + 1920) {
                        sources[i].fifo.pad_zeros((max_count - sources[i].fifo.count) & ~(size_t)1);
                    }
                }

                size_t min_count = max_count;
                for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                    if (!sources[i].enabled) continue;
                    if (sources[i].fifo.count < min_count) min_count = sources[i].fifo.count;
                }

                while (any_enabled && min_count >= 2 && total_frames_written < max_allowed_frames) {
                    size_t pair_n = std::min<size_t>(min_count, 2048) & ~(size_t)1;
                    if (pair_n == 0) break;
                    std::fill(chunk_mix.begin(), chunk_mix.begin() + pair_n, 0.0f);
                    std::fill(chunk_sys.begin(), chunk_sys.begin() + pair_n, 0.0f);
                    std::fill(chunk_mic.begin(), chunk_mic.begin() + pair_n, 0.0f);
                    bool has_mic = false, has_sys = false;
                    for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                        AudioSource& s = sources[i];
                        if (!s.enabled) continue;
                        s.fifo.read(chunk_src[i].data(), pair_n);
                        if (s.track >= 0) {
                            std::lock_guard<std::mutex> lk(mux_mutex);
                            if (mux) ffmpeg_muxer_write_audio_samples_track(mux, s.track, chunk_src[i].data(), (uint32_t)(pair_n / 2), 0);
                        }
                        if (s.is_mic) {
                            has_mic = true;
                            for (size_t k = 0; k < pair_n; k++) {
                                chunk_mic[k] += chunk_src[i][k];
                                chunk_mix[k] += chunk_src[i][k];
                            }
                        } else {
                            has_sys = true;
                            for (size_t k = 0; k < pair_n; k++) {
                                chunk_sys[k] += chunk_src[i][k];
                                chunk_mix[k] += chunk_src[i][k];
                            }
                        }
                    }
                    for (size_t k = 0; k < pair_n; k++) {
                        chunk_mix[k] = clamp_v(chunk_mix[k], -1.0f, 1.0f);
                        chunk_sys[k] = clamp_v(chunk_sys[k], -1.0f, 1.0f);
                        chunk_mic[k] = clamp_v(chunk_mic[k], -1.0f, 1.0f);
                    }
                    bool split_mic_sys = wav_active && has_mic && has_sys;
                    {
                        std::lock_guard<std::mutex> lk(mux_mutex);
                        if (mux) {
                            const float* main_ptr = split_mic_sys ? chunk_mic.data() : chunk_mix.data();
                            ffmpeg_muxer_write_audio_samples_track(mux, SOURCE_MIX_TRACK, main_ptr, (uint32_t)(pair_n / 2), 0);
                        }
                        if (stream_mux) {
                            ffmpeg_muxer_write_audio_samples_track(stream_mux, SOURCE_MIX_TRACK, chunk_mix.data(), (uint32_t)(pair_n / 2), 0);
                        }
                    }
                    if (wav_active) {
                        wav_out.write_samples_f32(has_sys ? chunk_sys.data() : chunk_mix.data(), pair_n);
                    }
                    total_frames_written += pair_n / 2;
                    did_read = true;
                    min_count = 2048;
                    for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                        if (!sources[i].enabled) continue;
                        if (sources[i].fifo.count < min_count) min_count = sources[i].fifo.count;
                    }
                }

                if (total_frames_written >= max_allowed_frames) {
                    for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                        if (sources[i].enabled && sources[i].fifo.count > AUDIO_BACKLOG_TRIM_FLOATS) {
                            sources[i].fifo.discard(sources[i].fifo.count - AUDIO_BACKLOG_KEEP_FLOATS);
                        }
                    }
                }

                if (!any_enabled && expected_frames > total_frames_written + AUDIO_GAP_FILL_FRAMES) {
                    size_t chunk_f = (size_t)std::min<uint64_t>(expected_frames - total_frames_written, 960);
                    size_t float_n = chunk_f * 2;
                    std::fill(chunk_mix.begin(), chunk_mix.begin() + float_n, 0.0f);
                    {
                        std::lock_guard<std::mutex> lk(mux_mutex);
                        if (mux) ffmpeg_muxer_write_audio_samples_track(mux, SOURCE_MIX_TRACK, chunk_mix.data(), (uint32_t)chunk_f, 0);
                    }
                    if (wav_active) wav_out.write_samples_f32(chunk_mix.data(), float_n);
                    total_frames_written += chunk_f;
                    did_read = true;
                }

                Sleep(did_read ? 3 : 5);
            }

            for (size_t i = 0; i < MAX_AUDIO_SOURCES; i++) {
                if (sources[i].proc_cap) process_audio_close(sources[i].proc_cap);
                sources[i].cap.destroy();
            }
            leave_mmcss(mmcss);
            CoUninitialize();
        });

        return true;
    }

    void stop() {
        if (!running.exchange(false, std::memory_order_acq_rel)) return;
        paused.store(false, std::memory_order_release);
        pause_begin_ns.store(0, std::memory_order_release);
        capture_active.store(false, std::memory_order_release);
        audio_active.store(false, std::memory_order_release);
        if (cap_thread.joinable()) cap_thread.join();
        if (aud_thread.joinable()) aud_thread.join();
        encoder_active.store(false, std::memory_order_release);
        if (frame_ready_event) SetEvent(frame_ready_event);
        if (enc_thread.joinable()) enc_thread.join();
        if (frame_ready_event) { CloseHandle(frame_ready_event); frame_ready_event = nullptr; }
        timeEndPeriod(1);
        cleanup();
        stream_live.store(false, std::memory_order_release);
    }

    void cleanup() {
        if (wav_active) { wav_out.close(); wav_active = false; }
        if (stream_mux) { ffmpeg_muxer_close(stream_mux); stream_mux = nullptr; }
        if (mux) { ffmpeg_muxer_close(mux); mux = nullptr; }
        if (enc) { ffmpeg_encoder_destroy(enc); enc = nullptr; }
        if (wgc_tex) { wgc_tex->Release(); wgc_tex = nullptr; }
        if (wgc) { wgc_capture_destroy(wgc); wgc = nullptr; }
        game_cap.destroy();
        dxgi.destroy();
    }
};

static BloodVoiceState g_test_voice_state;
static bool g_test_voice_init = false;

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
    size_t total = (size_t)frame_count * (size_t)channels;
    if (!samples || total == 0) return;
    if (!g_test_voice_init) {
        blood_dsp_voice_init(&g_test_voice_state, 48000.0f);
        g_test_voice_init = true;
    }
    blood_dsp_voice_configure(&g_test_voice_state, sample_rate, noise_suppression, ns_mode, ns_strength, compressor, comp_amount, gain_db, volume);
    blood_dsp_voice_process(&g_test_voice_state, samples, total, channels);
}

extern "C" void lifescreen_dsp_test_mic_process(
    float* samples,
    uint32_t frame_count,
    uint32_t channels,
    float sample_rate,
    bool noise_suppression,
    float ns_strength,
    bool compressor,
    float comp_amount,
    float gain_db,
    float volume
) {
    lifescreen_dsp_test_mic_process_ex(samples, frame_count, channels, sample_rate, noise_suppression, 0, ns_strength, compressor, comp_amount, gain_db, volume);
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
    std::vector<AudioDevEntry> empty_devs;
    BloodPipeline pipe;
    bool ok = pipe.start(st, "blood_full_headless.mkv", nullptr, empty_devs, empty_devs);
    if (ok) {
        Sleep((secs > 0 ? secs : 2) * 1000);
        pipe.stop();
    }
    printf("Blood headless: ok=%d captured=%llu encoded=%llu dropped=%llu bytes=%llu\n",
        ok ? 1 : 0,
        (unsigned long long)pipe.captured_frames.load(),
        (unsigned long long)pipe.encoded_frames.load(),
        (unsigned long long)pipe.dropped_frames.load(),
        (unsigned long long)pipe.file_bytes.load());
    CoUninitialize();
    return ok ? 1 : 0;
}

static LONG WINAPI ls_crash_filter(EXCEPTION_POINTERS* info) {
    std::string log_path = get_config_dir() + "\\crash.log";
    HANDLE hf = CreateFileA(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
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
    DWORD con_pids[2] = {0, 0};
    if (headless_ms == 0 && GetConsoleProcessList(con_pids, 2) == 1) {
        FreeConsole();
    }
    SetUnhandledExceptionFilter(ls_crash_filter);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetProcessDpiAwarenessContext((DPI_AWARENESS_CONTEXT)-4);

    if (!imgui_window_create(1080, 740, "LifeScreen Recorder")) {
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
    st.low_end_mode = detect_low_end_hardware();
    st.target_fps = st.low_end_mode ? 30 : 60;
    st.quality_cqp = 20;
    st.target_bitrate_kbps = st.low_end_mode ? 6000 : 15000;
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

    st.language = detect_system_language();
    load_config(st);

    BloodPipeline pipe;
    DxgiCapture preview;
    uint64_t start_ms = qpc_now_ns() / 1000000ULL;
    uint64_t last_prev_ms = 0;
    uint64_t last_meter_ms = 0;
    float idle_sys1 = 0.0f, idle_sys2 = 0.0f, idle_mic1 = 0.0f, idle_mic2 = 0.0f;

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

        if (!pipe.running.load() && (now_ms - last_meter_ms >= 60)) {
            last_meter_ms = now_ms;
            if (st.record_system_audio) {
                std::wstring id = (st.selected_audio_output > 0 && (size_t)(st.selected_audio_output - 1) < outs.size()) ? outs[st.selected_audio_output - 1].id : L"";
                idle_sys1 = std::min(1.0f, get_device_peak(eRender, id) * st.system_volume);
            } else idle_sys1 = 0.0f;
            if (st.record_system_audio2) {
                std::wstring id = (st.selected_audio_output2 > 0 && (size_t)(st.selected_audio_output2 - 1) < outs.size()) ? outs[st.selected_audio_output2 - 1].id : L"";
                idle_sys2 = std::min(1.0f, get_device_peak(eRender, id) * st.system_volume2);
            } else idle_sys2 = 0.0f;
            if (st.record_microphone) {
                std::wstring id = (st.selected_audio_input > 0 && (size_t)(st.selected_audio_input - 1) < ins.size()) ? ins[st.selected_audio_input - 1].id : L"";
                idle_mic1 = std::min(1.0f, get_device_peak(eCapture, id) * st.mic_volume);
            } else idle_mic1 = 0.0f;
            if (st.record_microphone2) {
                std::wstring id = (st.selected_audio_input2 > 0 && (size_t)(st.selected_audio_input2 - 1) < ins.size()) ? ins[st.selected_audio_input2 - 1].id : L"";
                idle_mic2 = std::min(1.0f, get_device_peak(eCapture, id) * st.mic_volume2);
            } else idle_mic2 = 0.0f;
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

        if (st.action_language_changed) {
            st.action_language_changed = false;
            st.language = clamp_v(st.language, 0, 17);
            save_config(st);
        }

        if (st.action_settings_changed) {
            st.action_settings_changed = false;
            if (pipe.running.load()) pipe.update_live_audio_cfg(st);
            save_config(st);
        }

        if (st.action_start_requested) {
            st.action_start_requested = false;
            if (!pipe.running.load()) {
                preview.destroy();
                if (st.output_dir[0] != '\0') {
                    SHCreateDirectoryExA(nullptr, st.output_dir, nullptr);
                }
                static const char* exts[] = { "mkv", "mp4", "mov", "webm", "wmv", "flv", "f4v", "m2ts" };
                const char* ext = exts[clamp_v(st.container_format, 0, 7)];
                SYSTEMTIME lt;
                GetLocalTime(&lt);
                char out_file[512];
                snprintf(out_file, sizeof(out_file), "%s\\LifeScreen_%04d-%02d-%02d_%02d-%02d-%02d.%s",
                    st.output_dir[0] ? st.output_dir : ".",
                    lt.wYear, lt.wMonth, lt.wDay, lt.wHour, lt.wMinute, lt.wSecond, ext);
                strncpy(st.last_recorded_path, out_file, sizeof(st.last_recorded_path) - 1);
                HWND th = (st.selected_window >= 0 && st.selected_window < (int)wins.size()) ? wins[st.selected_window].hwnd : nullptr;
                pipe.start(st, out_file, th, outs, ins);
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

        bool is_rec = pipe.running.load();
        if (is_rec) pipe.update_live_audio_cfg(st);
        st.state = is_rec ? (pipe.paused.load() ? 3 : 2) : 0;
        st.stream_is_live = pipe.stream_live.load();
        st.duration_sec = (double)pipe.duration_ns.load() / 1e9;
        st.file_bytes = pipe.file_bytes.load();
        st.captured_frames = pipe.captured_frames.load();
        st.encoded_frames = pipe.encoded_frames.load();
        st.dropped_frames = pipe.dropped_frames.load();
        st.current_fps = blood_ui_calc_fps(st.encoded_frames, st.duration_sec);
        st.bitrate_kbps = blood_ui_bitrate_kbps(st.file_bytes, st.duration_sec);
        st.sys_audio_level = is_rec ? pipe.sys_peak.load() : idle_sys1;
        st.sys_audio_level2 = is_rec ? pipe.sys_peak2.load() : idle_sys2;
        st.mic_audio_level = is_rec ? pipe.mic_peak.load() : idle_mic1;
        st.mic_audio_level2 = is_rec ? pipe.mic_peak2.load() : idle_mic2;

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
