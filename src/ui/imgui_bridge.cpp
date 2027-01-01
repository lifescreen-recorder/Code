#include "imgui_bridge.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>
#include <commdlg.h>
#include <d3d11.h>
#include <shlobj.h>
#include <shellapi.h>
#include <winhttp.h>
#include <stdio.h>
#include <string.h>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <audioclient.h>
#include <psapi.h>
#include <math.h>
#include "camera_engine.h"
#include "screenshot_engine.h"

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
);

#ifndef LIFESCREEN_VERSION
#define LIFESCREEN_VERSION "0.1.5"
#endif

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

extern "C" const char* blood_tr_ptr(int id, int lang);
extern "C" uint32_t blood_ui_theme_color_u32(int theme, int role);
extern "C" int blood_ui_theme_is_dark(int theme);
extern "C" uint32_t blood_ui_status_color_u32(int state);
extern "C" int blood_ui_semver_cmp(const uint8_t* a, size_t a_len, const uint8_t* b, size_t b_len);

static inline ImVec4 u32_to_imvec4(uint32_t c) {
    return ImVec4(
        (float)(c & 0xFF) / 255.0f,
        (float)((c >> 8) & 0xFF) / 255.0f,
        (float)((c >> 16) & 0xFF) / 255.0f,
        (float)((c >> 24) & 0xFF) / 255.0f
    );
}

static inline const char* tr(int lang, const char* en, const char* uk, const char* zh, const char* de, const char* fr, const char* pl) {
    switch (lang) {
        case 1: return uk;
        case 2: return zh;
        case 3: return de;
        case 4: return fr;
        case 5: return pl;
        default: return en;
    }
}

struct AppAudioSession {
    DWORD pid;
    char name[128];
    float volume;
    bool mute;
    bool valid;
};

#define MAX_AUDIO_SESSIONS 32
static AppAudioSession g_audioSessions[MAX_AUDIO_SESSIONS];
static int g_audioSessionCount = 0;
static DWORD g_lastAudioSessionRefresh = 0;
static bool g_showAppMixerPopup = false;
static bool g_showAudioFiltersPopup = false;
static bool g_showCameraOverlayPopup = false;
static bool g_micTestActive = false;
static volatile float g_micTestLevel = 0.0f;
static volatile LONG g_speakerTestRunning = 0;
static volatile LONG g_micTestRunning = 0;
static HANDLE g_micTestThread = NULL;

struct SpeakerTestParams {
    int device_index;
    float volume;
};

struct MicTestParams {
    int input_index;
    int output_index;
    volatile bool noise_suppression;
    volatile int ns_mode;
    volatile float ns_strength;
    volatile bool compressor;
    volatile float comp_amount;
    volatile float gain_db;
    volatile float volume;
};

static MicTestParams g_micTestParams = {0};

static IMMDevice* get_mmdevice_by_index(IMMDeviceEnumerator* pEnum, EDataFlow flow, int index) {
    if (!pEnum) return NULL;
    IMMDevice* pDevice = NULL;
    if (index <= 0) {
        pEnum->GetDefaultAudioEndpoint(flow, eMultimedia, &pDevice);
        return pDevice;
    }
    IMMDeviceCollection* pCol = NULL;
    if (SUCCEEDED(pEnum->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &pCol)) && pCol) {
        UINT count = 0;
        pCol->GetCount(&count);
        UINT target = (UINT)(index - 1);
        if (target < count) {
            pCol->Item(target, &pDevice);
        }
        pCol->Release();
    }
    if (!pDevice) {
        pEnum->GetDefaultAudioEndpoint(flow, eMultimedia, &pDevice);
    }
    return pDevice;
}

static DWORD WINAPI speaker_test_thread_proc(LPVOID lpParam) {
    SpeakerTestParams* p = (SpeakerTestParams*)lpParam;
    int dev_idx = p ? p->device_index : 0;
    float vol = p ? p->volume : 1.0f;
    if (p) free(p);

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* pEnum = NULL;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&pEnum)) && pEnum) {
        IMMDevice* pDev = get_mmdevice_by_index(pEnum, eRender, dev_idx);
        pEnum->Release();
        if (pDev) {
            IAudioClient* pClient = NULL;
            if (SUCCEEDED(pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&pClient)) && pClient) {
                WAVEFORMATEX* pwfx = NULL;
                if (SUCCEEDED(pClient->GetMixFormat(&pwfx)) && pwfx) {
                    if (SUCCEEDED(pClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 2000000, 0, pwfx, NULL))) {
                        IAudioRenderClient* pRender = NULL;
                        UINT32 bufFrames = 0;
                        pClient->GetBufferSize(&bufFrames);
                        if (SUCCEEDED(pClient->GetService(__uuidof(IAudioRenderClient), (void**)&pRender)) && pRender) {
                            pClient->Start();
                            const double sr = (double)pwfx->nSamplesPerSec;
                            const int ch = pwfx->nChannels;
                            const bool is_float = (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
                                (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->wBitsPerSample == 32);
                            const double freqs[3] = { 523.25, 659.25, 783.99 };
                            const UINT32 total_frames = (UINT32)(sr * 0.72);
                            UINT32 written = 0;
                            double phase = 0.0;
                            float gain = (vol > 1.5f ? 1.5f : (vol < 0.05f ? 0.25f : vol)) * 0.22f;

                            while (written < total_frames) {
                                UINT32 pad = 0;
                                pClient->GetCurrentPadding(&pad);
                                UINT32 avail = (bufFrames > pad) ? (bufFrames - pad) : 0;
                                if (avail == 0) {
                                    Sleep(5);
                                    continue;
                                }
                                UINT32 to_write = total_frames - written;
                                if (to_write > avail) to_write = avail;
                                BYTE* pData = NULL;
                                if (SUCCEEDED(pRender->GetBuffer(to_write, &pData)) && pData) {
                                    for (UINT32 i = 0; i < to_write; i++) {
                                        UINT32 idx = written + i;
                                        double t = (double)idx / sr;
                                        int note = (t < 0.24) ? 0 : (t < 0.48 ? 1 : 2);
                                        double nt = t - note * 0.24;
                                        double env = 1.0;
                                        if (nt < 0.015) env = nt / 0.015;
                                        else if (nt > 0.18) env = (0.24 - nt) / 0.06;
                                        if (env < 0.0) env = 0.0;
                                        phase += 2.0 * 3.14159265358979323846 * freqs[note] / sr;
                                        float s = (float)(sin(phase) * env * gain);
                                        if (is_float) {
                                            float* fbuf = (float*)pData;
                                            for (int c = 0; c < ch; c++) fbuf[i * ch + c] = s;
                                        } else {
                                            short* sbuf = (short*)pData;
                                            short sv = (short)(s * 32767.0f);
                                            for (int c = 0; c < ch; c++) sbuf[i * ch + c] = sv;
                                        }
                                    }
                                    pRender->ReleaseBuffer(to_write, 0);
                                    written += to_write;
                                } else {
                                    break;
                                }
                            }
                            Sleep(220);
                            pClient->Stop();
                            pRender->Release();
                        }
                    }
                    CoTaskMemFree(pwfx);
                }
                pClient->Release();
            }
            pDev->Release();
        }
    }
    CoUninitialize();
    InterlockedExchange(&g_speakerTestRunning, 0);
    return 0;
}

static void trigger_speaker_test(int device_index, float volume) {
    if (InterlockedCompareExchange(&g_speakerTestRunning, 1, 0) != 0) return;
    SpeakerTestParams* p = (SpeakerTestParams*)malloc(sizeof(SpeakerTestParams));
    if (!p) {
        InterlockedExchange(&g_speakerTestRunning, 0);
        return;
    }
    p->device_index = device_index;
    p->volume = volume;
    HANDLE h = CreateThread(NULL, 0, speaker_test_thread_proc, p, 0, NULL);
    if (h) CloseHandle(h);
    else {
        free(p);
        InterlockedExchange(&g_speakerTestRunning, 0);
    }
}

static DWORD WINAPI mic_test_thread_proc(LPVOID lpParam) {
    (void)lpParam;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* pEnum = NULL;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&pEnum)) && pEnum) {
        IMMDevice* pCapDev = get_mmdevice_by_index(pEnum, eCapture, g_micTestParams.input_index);
        IMMDevice* pRenDev = get_mmdevice_by_index(pEnum, eRender, g_micTestParams.output_index);
        pEnum->Release();

        IAudioClient* pCapClient = NULL;
        IAudioClient* pRenClient = NULL;
        if (pCapDev && pRenDev &&
            SUCCEEDED(pCapDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&pCapClient)) &&
            SUCCEEDED(pRenDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&pRenClient))) {
            WAVEFORMATEX* capWfx = NULL;
            WAVEFORMATEX* renWfx = NULL;
            if (SUCCEEDED(pCapClient->GetMixFormat(&capWfx)) && SUCCEEDED(pRenClient->GetMixFormat(&renWfx)) && capWfx && renWfx) {
                if (SUCCEEDED(pCapClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000, 0, capWfx, NULL)) &&
                    SUCCEEDED(pRenClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000, 0, renWfx, NULL))) {
                    IAudioCaptureClient* pCap = NULL;
                    IAudioRenderClient* pRen = NULL;
                    UINT32 renBufFrames = 0;
                    pRenClient->GetBufferSize(&renBufFrames);
                    if (SUCCEEDED(pCapClient->GetService(__uuidof(IAudioCaptureClient), (void**)&pCap)) &&
                        SUCCEEDED(pRenClient->GetService(__uuidof(IAudioRenderClient), (void**)&pRen))) {
                        pCapClient->Start();
                        pRenClient->Start();
                        float tmpBuf[4096 * 2];
                        while (InterlockedCompareExchange(&g_micTestRunning, 1, 1) == 1) {
                            UINT32 pktLen = 0;
                            if (FAILED(pCap->GetNextPacketSize(&pktLen)) || pktLen == 0) {
                                Sleep(4);
                                continue;
                            }
                            while (pktLen > 0 && InterlockedCompareExchange(&g_micTestRunning, 1, 1) == 1) {
                                BYTE* capData = NULL;
                                UINT32 numFrames = 0;
                                DWORD flags = 0;
                                if (FAILED(pCap->GetBuffer(&capData, &numFrames, &flags, NULL, NULL))) break;
                                UINT32 procFrames = (numFrames > 4096) ? 4096 : numFrames;
                                UINT32 capCh = capWfx->nChannels ? capWfx->nChannels : 1;
                                if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                                    memset(tmpBuf, 0, procFrames * 2 * sizeof(float));
                                } else {
                                    const float* fsrc = (const float*)capData;
                                    for (UINT32 i = 0; i < procFrames; i++) {
                                        float l = fsrc[i * capCh];
                                        float r = (capCh > 1) ? fsrc[i * capCh + 1] : l;
                                        tmpBuf[i * 2] = l;
                                        tmpBuf[i * 2 + 1] = r;
                                    }
                                }
                                pCap->ReleaseBuffer(numFrames);

                                lifescreen_dsp_test_mic_process_ex(
                                    tmpBuf,
                                    procFrames,
                                    2,
                                    (float)capWfx->nSamplesPerSec,
                                    g_micTestParams.noise_suppression,
                                    (uint32_t)g_micTestParams.ns_mode,
                                    g_micTestParams.ns_strength,
                                    g_micTestParams.compressor,
                                    g_micTestParams.comp_amount,
                                    g_micTestParams.gain_db,
                                    g_micTestParams.volume
                                );

                                float peak_after = 0.0f;
                                for (UINT32 i = 0; i < procFrames * 2; i++) {
                                    float av = tmpBuf[i] < 0.0f ? -tmpBuf[i] : tmpBuf[i];
                                    if (av > peak_after) peak_after = av;
                                }
                                if (peak_after > 1.0f) peak_after = 1.0f;
                                g_micTestLevel = peak_after;

                                UINT32 pad = 0;
                                pRenClient->GetCurrentPadding(&pad);
                                UINT32 avail = (renBufFrames > pad) ? (renBufFrames - pad) : 0;
                                UINT32 outFrames = (procFrames < avail) ? procFrames : avail;
                                if (outFrames > 0) {
                                    BYTE* renData = NULL;
                                    if (SUCCEEDED(pRen->GetBuffer(outFrames, &renData)) && renData) {
                                        float* fdst = (float*)renData;
                                        UINT32 renCh = renWfx->nChannels ? renWfx->nChannels : 2;
                                        for (UINT32 i = 0; i < outFrames; i++) {
                                            float l = tmpBuf[i * 2];
                                            float r = tmpBuf[i * 2 + 1];
                                            for (UINT32 c = 0; c < renCh; c++) {
                                                fdst[i * renCh + c] = (c == 0) ? l : r;
                                            }
                                        }
                                        pRen->ReleaseBuffer(outFrames, 0);
                                    }
                                }
                                pCap->GetNextPacketSize(&pktLen);
                            }
                        }
                        pCapClient->Stop();
                        pRenClient->Stop();
                        pCap->Release();
                        pRen->Release();
                    }
                }
                if (capWfx) CoTaskMemFree(capWfx);
                if (renWfx) CoTaskMemFree(renWfx);
            }
        }
        if (pCapClient) pCapClient->Release();
        if (pRenClient) pRenClient->Release();
        if (pCapDev) pCapDev->Release();
        if (pRenDev) pRenDev->Release();
    }
    CoUninitialize();
    return 0;
}

static void update_mic_test_state(bool want_active, const UiState* state) {
    g_micTestParams.input_index = state->selected_audio_input;
    g_micTestParams.output_index = state->selected_audio_output;
    g_micTestParams.noise_suppression = state->mic_noise_suppression;
    g_micTestParams.ns_mode = state->mic_ns_mode;
    g_micTestParams.ns_strength = state->mic_ns_strength;
    g_micTestParams.compressor = state->mic_compressor;
    g_micTestParams.comp_amount = state->mic_comp_amount;
    g_micTestParams.gain_db = state->mic_gain_db;
    g_micTestParams.volume = state->mic_volume;

    if (want_active && !g_micTestThread) {
        InterlockedExchange(&g_micTestRunning, 1);
        g_micTestThread = CreateThread(NULL, 0, mic_test_thread_proc, NULL, 0, NULL);
        if (!g_micTestThread) InterlockedExchange(&g_micTestRunning, 0);
    } else if (!want_active && g_micTestThread) {
        InterlockedExchange(&g_micTestRunning, 0);
        WaitForSingleObject(g_micTestThread, 500);
        CloseHandle(g_micTestThread);
        g_micTestThread = NULL;
        g_micTestLevel = 0.0f;
    }
}

static void refresh_audio_sessions(void) {
    IMMDeviceEnumerator *pEnumerator = NULL;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator), (void**)&pEnumerator
    );
    if (FAILED(hr) || !pEnumerator) return;

    IMMDevice *pDevice = NULL;
    hr = pEnumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &pDevice);
    pEnumerator->Release();
    if (FAILED(hr) || !pDevice) return;

    IAudioSessionManager2 *pSessionManager = NULL;
    hr = pDevice->Activate(
        __uuidof(IAudioSessionManager2), CLSCTX_ALL, NULL, (void**)&pSessionManager
    );
    pDevice->Release();
    if (FAILED(hr) || !pSessionManager) return;

    IAudioSessionEnumerator *pSessionEnum = NULL;
    hr = pSessionManager->GetSessionEnumerator(&pSessionEnum);
    pSessionManager->Release();
    if (FAILED(hr) || !pSessionEnum) return;

    int count = 0;
    pSessionEnum->GetCount(&count);

    g_audioSessionCount = 0;
    DWORD currentPid = GetCurrentProcessId();

    for (int i = 0; i < count && g_audioSessionCount < MAX_AUDIO_SESSIONS; i++) {
        IAudioSessionControl *pBasicControl = NULL;
        if (FAILED(pSessionEnum->GetSession(i, &pBasicControl)) || !pBasicControl) continue;

        IAudioSessionControl2 *pControl2 = NULL;
        hr = pBasicControl->QueryInterface(__uuidof(IAudioSessionControl2), (void**)&pControl2);
        pBasicControl->Release();
        if (FAILED(hr) || !pControl2) continue;

        AudioSessionState state;
        pControl2->GetState(&state);
        if (state == AudioSessionStateExpired) {
            pControl2->Release();
            continue;
        }

        DWORD pid = 0;
        pControl2->GetProcessId(&pid);

        if (pid == currentPid) {
            pControl2->Release();
            continue;
        }

        char appName[128] = "System Sounds";
        if (pControl2->IsSystemSoundsSession() == S_OK) {
            snprintf(appName, sizeof(appName), "System Sounds");
        } else if (pid > 0) {
            HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (hProcess) {
                char fullPath[MAX_PATH] = {0};
                DWORD pathLen = MAX_PATH;
                if (QueryFullProcessImageNameA(hProcess, 0, fullPath, &pathLen)) {
                    const char *slash = strrchr(fullPath, '\\');
                    const char *base = slash ? slash + 1 : fullPath;
                    snprintf(appName, sizeof(appName), "%s", base);
                }
                CloseHandle(hProcess);
            } else {
                snprintf(appName, sizeof(appName), "App (PID %lu)", pid);
            }
        }

        ISimpleAudioVolume *pSimpleVolume = NULL;
        hr = pControl2->QueryInterface(__uuidof(ISimpleAudioVolume), (void**)&pSimpleVolume);
        if (SUCCEEDED(hr) && pSimpleVolume) {
            float vol = 1.0f;
            BOOL mute = FALSE;
            pSimpleVolume->GetMasterVolume(&vol);
            pSimpleVolume->GetMute(&mute);

            bool exists = false;
            for (int s = 0; s < g_audioSessionCount; s++) {
                if (g_audioSessions[s].pid == pid && pid != 0) {
                    exists = true;
                    break;
                }
            }
            if (!exists) {
                AppAudioSession &sess = g_audioSessions[g_audioSessionCount++];
                sess.pid = pid;
                snprintf(sess.name, sizeof(sess.name), "%s", appName);
                sess.volume = vol;
                sess.mute = mute ? true : false;
                sess.valid = true;
            }
            pSimpleVolume->Release();
        }
        pControl2->Release();
    }

    pSessionEnum->Release();
    g_lastAudioSessionRefresh = GetTickCount();
}

static void apply_app_volume(DWORD pid, float volume, bool mute) {
    if (pid == 0) return;

    IMMDeviceEnumerator *pEnumerator = NULL;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&pEnumerator)) || !pEnumerator) return;

    IMMDevice *pDevice = NULL;
    if (FAILED(pEnumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &pDevice)) || !pDevice) {
        pEnumerator->Release();
        return;
    }
    pEnumerator->Release();

    IAudioSessionManager2 *pSessionManager = NULL;
    if (FAILED(pDevice->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, NULL, (void**)&pSessionManager)) || !pSessionManager) {
        pDevice->Release();
        return;
    }
    pDevice->Release();

    IAudioSessionEnumerator *pSessionEnum = NULL;
    if (FAILED(pSessionManager->GetSessionEnumerator(&pSessionEnum)) || !pSessionEnum) {
        pSessionManager->Release();
        return;
    }
    pSessionManager->Release();

    int count = 0;
    pSessionEnum->GetCount(&count);

    for (int i = 0; i < count; i++) {
        IAudioSessionControl *pBasicControl = NULL;
        if (FAILED(pSessionEnum->GetSession(i, &pBasicControl)) || !pBasicControl) continue;

        IAudioSessionControl2 *pControl2 = NULL;
        HRESULT hr = pBasicControl->QueryInterface(__uuidof(IAudioSessionControl2), (void**)&pControl2);
        pBasicControl->Release();
        if (FAILED(hr) || !pControl2) continue;

        DWORD sessionPid = 0;
        pControl2->GetProcessId(&sessionPid);

        if (sessionPid == pid) {
            ISimpleAudioVolume *pSimpleVolume = NULL;
            hr = pControl2->QueryInterface(__uuidof(ISimpleAudioVolume), (void**)&pSimpleVolume);
            if (SUCCEEDED(hr) && pSimpleVolume) {
                pSimpleVolume->SetMasterVolume(volume, NULL);
                pSimpleVolume->SetMute(mute ? TRUE : FALSE, NULL);
                pSimpleVolume->Release();
            }
            pControl2->Release();
            break;
        }
        pControl2->Release();
    }
    pSessionEnum->Release();
}

static void render_app_audio_mixer_ui(int lang) {
    DWORD now = GetTickCount();
    if (now - g_lastAudioSessionRefresh > 2000 || g_audioSessionCount == 0) {
        refresh_audio_sessions();
    }

    ImGui::TextColored(ImVec4(0.20f, 0.65f, 1.00f, 1.00f), "%s",
        blood_tr_ptr(0, lang));
    ImGui::Spacing();

    if (ImGui::Button(blood_tr_ptr(1, lang))) {
        refresh_audio_sessions();
    }

    ImGui::Spacing();

    if (g_audioSessionCount == 0) {
        ImGui::TextDisabled("%s", blood_tr_ptr(2, lang));
    } else {
        for (int i = 0; i < g_audioSessionCount; i++) {
            AppAudioSession &sess = g_audioSessions[i];
            ImGui::PushID(i * 100);

            bool mute = sess.mute;
            if (ImGui::Checkbox("##mute", &mute)) {
                sess.mute = mute;
                apply_app_volume(sess.pid, sess.volume, sess.mute);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", sess.mute ? blood_tr_ptr(3, lang) : blood_tr_ptr(4, lang));
            }

            ImGui::SameLine();
            int vol_percent = (int)(sess.volume * 100.0f + 0.5f);
            char label[256];
            snprintf(label, sizeof(label), "%s (%d%%)", sess.name, vol_percent);

            ImGui::SetNextItemWidth(200.0f);
            if (ImGui::SliderInt(label, &vol_percent, 0, 100)) {
                sess.volume = vol_percent / 100.0f;
                apply_app_volume(sess.pid, sess.volume, sess.mute);
            }

            ImGui::PopID();
        }
    }
}

static int get_monitor_refresh_rate(void) {
    DEVMODEA dm = {0};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &dm)) {
        if (dm.dmDisplayFrequency > 0) {
            return (int)dm.dmDisplayFrequency;
        }
    }
    return 60;
}

static bool pick_folder_dialog(char* out_path, size_t max_len, HWND parent_hwnd) {
    BROWSEINFOA bi = {0};
    bi.hwndOwner = parent_hwnd;
    bi.lpszTitle = "Select Destination Folder for Recordings";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;

    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (pidl != NULL) {
        char path[MAX_PATH] = {0};
        if (SHGetPathFromIDListA(pidl, path)) {
            strncpy(out_path, path, max_len - 1);
            out_path[max_len - 1] = '\0';
            CoTaskMemFree(pidl);
            return true;
        }
        CoTaskMemFree(pidl);
    }
    return false;
}

// Global DX11 & Window Handles
static HWND                     g_hWnd = NULL;
static ID3D11Device*            g_pd3dDevice = NULL;
static ID3D11DeviceContext*     g_pd3dDeviceContext = NULL;
static IDXGISwapChain*          g_pSwapChain = NULL;
static ID3D11RenderTargetView*  g_mainRenderTargetView = NULL;
static bool                     g_bExitRequested = false;
static bool                     g_hotkey_start_triggered = false;
static bool                     g_hotkey_pause_triggered = false;

// Overlay Window & State
static HWND                     g_hOverlayWnd = NULL;
static int                      g_overlayHours = 0;
static int                      g_overlayMins = 0;
static int                      g_overlaySecs = 0;
static int                      g_overlayFps = 60;
static int                      g_currentHotkeyPreset = -1;

// Live Screen Preview Engine State
static ID3D11Texture2D*          g_pPreviewTexture = NULL;
static ID3D11ShaderResourceView* g_pPreviewSRV = NULL;
static ID3D11Texture2D*          g_pPreviewSharedOpenedTexture = NULL;
static ID3D11Texture2D*          g_pPreviewBridgeSrcTex = NULL;
static ID3D11Device*             g_pPreviewBridgeSrcDev = NULL;
static int                       g_previewBridgeW = 0;
static int                       g_previewBridgeH = 0;
static HANDLE                    g_previewSharedHandle = NULL;
static int                       g_previewWidth = 0;
static int                       g_previewHeight = 0;
static bool                      g_previewEnabled = false;
static bool                      g_skipCurrentFrameRender = false;
static bool                      g_isCurrentlyRecording = false;
static bool                      g_previewPaused = false;
static uint64_t                  g_previewFrameCount = 0;
static CRITICAL_SECTION          g_previewCs;
static bool                      g_previewCsInit = false;

static void reset_preview_shared_cache(void) {
    if (g_pPreviewSharedOpenedTexture) {
        g_pPreviewSharedOpenedTexture->Release();
        g_pPreviewSharedOpenedTexture = NULL;
    }
    if (g_pPreviewBridgeSrcTex) {
        g_pPreviewBridgeSrcTex->Release();
        g_pPreviewBridgeSrcTex = NULL;
    }
    g_pPreviewBridgeSrcDev = NULL;
    g_previewBridgeW = 0;
    g_previewBridgeH = 0;
    g_previewSharedHandle = NULL;
}

extern "C" {
void imgui_set_preview_enabled(bool enabled) {
    g_previewEnabled = enabled;
}

bool imgui_is_preview_enabled(void) {
    return g_previewEnabled;
}

void imgui_update_preview_d3d11(void* d3d11_texture, int width, int height) {
    if (!d3d11_texture || !g_previewEnabled || g_previewPaused || !g_pd3dDevice || !g_pd3dDeviceContext) return;

    // Zero-overhead when minimized or hidden (user is in full-screen or focused on a game)
    if (g_hWnd && (IsIconic(g_hWnd) || !IsWindowVisible(g_hWnd))) return;

    // Throttle preview texture copying to avoid competing with game GPU / CPU bandwidth
    static DWORD s_lastPreviewUpdate = 0;
    DWORD now = GetTickCount();
    DWORD min_interval = (g_hWnd && GetForegroundWindow() != g_hWnd) ? 66 : 33; // 15 FPS when in background, 30 FPS in foreground
    if (now - s_lastPreviewUpdate < min_interval) return;
    s_lastPreviewUpdate = now;

    if (!g_previewCsInit) {
        InitializeCriticalSection(&g_previewCs);
        g_previewCsInit = true;
    }
    EnterCriticalSection(&g_previewCs);

    ID3D11Texture2D* srcTex = (ID3D11Texture2D*)d3d11_texture;

    int req_w = (width > 0) ? width : 1920;
    int req_h = (height > 0) ? height : 1080;

    if (!g_pPreviewTexture || g_previewWidth != req_w || g_previewHeight != req_h) {
        if (g_pPreviewSRV) { g_pPreviewSRV->Release(); g_pPreviewSRV = NULL; }
        if (g_pPreviewTexture) { g_pPreviewTexture->Release(); g_pPreviewTexture = NULL; }
        reset_preview_shared_cache();

        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = (UINT)req_w;
        desc.Height = (UINT)req_h;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;

        HRESULT hr = g_pd3dDevice->CreateTexture2D(&desc, NULL, &g_pPreviewTexture);
        if (SUCCEEDED(hr) && g_pPreviewTexture) {
            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
            srvDesc.Format = desc.Format;
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = 1;
            g_pd3dDevice->CreateShaderResourceView(g_pPreviewTexture, &srvDesc, &g_pPreviewSRV);
            g_previewWidth = req_w;
            g_previewHeight = req_h;
        }
    }

    if (g_pPreviewTexture && g_pd3dDeviceContext) {
        ID3D11Device* srcDev = NULL;
        srcTex->GetDevice(&srcDev);
        if (srcDev == g_pd3dDevice) {
            g_pd3dDeviceContext->CopyResource((ID3D11Resource*)g_pPreviewTexture, (ID3D11Resource*)srcTex);
            if (srcDev) srcDev->Release();
        } else {
            D3D11_TEXTURE2D_DESC srcDesc = {};
            srcTex->GetDesc(&srcDesc);

            if ((srcDesc.MiscFlags & D3D11_RESOURCE_MISC_SHARED) != 0) {
                if (srcDev) srcDev->Release();
                IDXGIResource* dxgiRes = NULL;
                if (SUCCEEDED(srcTex->QueryInterface(__uuidof(IDXGIResource), (void**)&dxgiRes)) && dxgiRes) {
                    HANDLE sharedHandle = NULL;
                    if (SUCCEEDED(dxgiRes->GetSharedHandle(&sharedHandle)) && sharedHandle) {
                        if (g_previewSharedHandle != sharedHandle || !g_pPreviewSharedOpenedTexture) {
                            reset_preview_shared_cache();
                            if (FAILED(g_pd3dDevice->OpenSharedResource(sharedHandle, __uuidof(ID3D11Texture2D), (void**)&g_pPreviewSharedOpenedTexture)) || !g_pPreviewSharedOpenedTexture) {
                                g_previewSharedHandle = NULL;
                            } else {
                                g_previewSharedHandle = sharedHandle;
                            }
                        }
                        if (g_pPreviewSharedOpenedTexture) {
                            g_pd3dDeviceContext->CopyResource((ID3D11Resource*)g_pPreviewTexture, (ID3D11Resource*)g_pPreviewSharedOpenedTexture);
                        }
                    } else {
                        reset_preview_shared_cache();
                    }
                    dxgiRes->Release();
                } else {
                    reset_preview_shared_cache();
                }
            } else if (srcDev) {
                if (!g_pPreviewBridgeSrcTex || g_pPreviewBridgeSrcDev != srcDev || g_previewBridgeW != req_w || g_previewBridgeH != req_h || !g_pPreviewSharedOpenedTexture) {
                    reset_preview_shared_cache();
                    D3D11_TEXTURE2D_DESC bdesc = {};
                    bdesc.Width = (UINT)req_w;
                    bdesc.Height = (UINT)req_h;
                    bdesc.MipLevels = 1;
                    bdesc.ArraySize = 1;
                    bdesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    bdesc.SampleDesc.Count = 1;
                    bdesc.Usage = D3D11_USAGE_DEFAULT;
                    bdesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                    bdesc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;

                    if (SUCCEEDED(srcDev->CreateTexture2D(&bdesc, NULL, &g_pPreviewBridgeSrcTex)) && g_pPreviewBridgeSrcTex) {
                        IDXGIResource* dxgiRes = NULL;
                        if (SUCCEEDED(g_pPreviewBridgeSrcTex->QueryInterface(__uuidof(IDXGIResource), (void**)&dxgiRes)) && dxgiRes) {
                            HANDLE sharedHandle = NULL;
                            if (SUCCEEDED(dxgiRes->GetSharedHandle(&sharedHandle)) && sharedHandle) {
                                if (SUCCEEDED(g_pd3dDevice->OpenSharedResource(sharedHandle, __uuidof(ID3D11Texture2D), (void**)&g_pPreviewSharedOpenedTexture)) && g_pPreviewSharedOpenedTexture) {
                                    g_previewSharedHandle = sharedHandle;
                                    g_pPreviewBridgeSrcDev = srcDev;
                                    g_previewBridgeW = req_w;
                                    g_previewBridgeH = req_h;
                                }
                            }
                            dxgiRes->Release();
                        }
                    }
                }
                if (g_pPreviewBridgeSrcTex && g_pPreviewSharedOpenedTexture) {
                    ID3D11DeviceContext* srcCtx = NULL;
                    srcDev->GetImmediateContext(&srcCtx);
                    if (srcCtx) {
                        srcCtx->CopyResource((ID3D11Resource*)g_pPreviewBridgeSrcTex, (ID3D11Resource*)srcTex);
                        srcCtx->Flush();
                        srcCtx->Release();
                        g_pd3dDeviceContext->CopyResource((ID3D11Resource*)g_pPreviewTexture, (ID3D11Resource*)g_pPreviewSharedOpenedTexture);
                    }
                }
                srcDev->Release();
            }
        }
        g_previewFrameCount++;
    }

    LeaveCriticalSection(&g_previewCs);
}

void imgui_update_preview_bgra(const uint8_t* bgra_data, int width, int height, int stride) {
    if (!bgra_data || !g_previewEnabled || g_previewPaused || !g_pd3dDevice || !g_pd3dDeviceContext) return;
    if (!g_previewCsInit) {
        InitializeCriticalSection(&g_previewCs);
        g_previewCsInit = true;
    }
    EnterCriticalSection(&g_previewCs);

    int req_w = (width > 0) ? width : 1920;
    int req_h = (height > 0) ? height : 1080;

    if (!g_pPreviewTexture || g_previewWidth != req_w || g_previewHeight != req_h) {
        if (g_pPreviewSRV) { g_pPreviewSRV->Release(); g_pPreviewSRV = NULL; }
        if (g_pPreviewTexture) { g_pPreviewTexture->Release(); g_pPreviewTexture = NULL; }

        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = (UINT)req_w;
        desc.Height = (UINT)req_h;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        HRESULT hr = g_pd3dDevice->CreateTexture2D(&desc, NULL, &g_pPreviewTexture);
        if (SUCCEEDED(hr) && g_pPreviewTexture) {
            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
            srvDesc.Format = desc.Format;
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = 1;
            g_pd3dDevice->CreateShaderResourceView(g_pPreviewTexture, &srvDesc, &g_pPreviewSRV);
            g_previewWidth = req_w;
            g_previewHeight = req_h;
        }
    }

    if (g_pPreviewTexture && g_pd3dDeviceContext) {
        g_pd3dDeviceContext->UpdateSubresource((ID3D11Resource*)g_pPreviewTexture, 0, NULL, bgra_data, stride, 0);
        g_previewFrameCount++;
    }

    LeaveCriticalSection(&g_previewCs);
}
}

static void create_render_target(void) {
    ID3D11Texture2D* pBackBuffer = NULL;
    if (g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer)) == S_OK && pBackBuffer) {
        g_pd3dDevice->CreateRenderTargetView(pBackBuffer, NULL, &g_mainRenderTargetView);
        pBackBuffer->Release();
    }
}

static void cleanup_render_target(void) {
    if (g_mainRenderTargetView) {
        g_mainRenderTargetView->Release();
        g_mainRenderTargetView = NULL;
    }
}

static bool g_hotkey_stream_triggered = false;
static bool g_hotkey_shot_region_triggered = false;
static bool g_hotkey_shot_full_triggered = false;

struct KeybindSlot {
    UINT mods;
    UINT vk;
    bool was_down;
};

static KeybindSlot g_keybinds[5] = {
    { 0, VK_F9, false },
    { MOD_CONTROL | MOD_SHIFT, 'P', false },
    { MOD_CONTROL | MOD_SHIFT, 'L', false },
    { MOD_CONTROL | MOD_SHIFT, 'S', false },
    { MOD_CONTROL | MOD_SHIFT, 'F', false },
};
static int g_listeningKeybind = -1;

static void format_keybind(const KeybindSlot* kb, char* out, size_t max_len) {
    out[0] = '\0';
    if (!kb || kb->vk == 0) {
        snprintf(out, max_len, "None");
        return;
    }
    if (kb->mods & MOD_CONTROL) strncat(out, "Ctrl + ", max_len - strlen(out) - 1);
    if (kb->mods & MOD_SHIFT) strncat(out, "Shift + ", max_len - strlen(out) - 1);
    if (kb->mods & MOD_ALT) strncat(out, "Alt + ", max_len - strlen(out) - 1);
    char kname[64] = { 0 };
    if (kb->vk >= VK_F1 && kb->vk <= VK_F12) {
        snprintf(kname, sizeof(kname), "F%u", (unsigned int)(kb->vk - VK_F1 + 1));
    } else if ((kb->vk >= 'A' && kb->vk <= 'Z') || (kb->vk >= '0' && kb->vk <= '9')) {
        snprintf(kname, sizeof(kname), "%c", (char)kb->vk);
    } else if (kb->vk == VK_SNAPSHOT) {
        snprintf(kname, sizeof(kname), "PrintScr");
    } else if (kb->vk == VK_SPACE) {
        snprintf(kname, sizeof(kname), "Space");
    } else if (kb->vk == VK_INSERT) {
        snprintf(kname, sizeof(kname), "Insert");
    } else if (kb->vk == VK_HOME) {
        snprintf(kname, sizeof(kname), "Home");
    } else if (kb->vk == VK_END) {
        snprintf(kname, sizeof(kname), "End");
    } else {
        UINT sc = MapVirtualKeyW(kb->vk, MAPVK_VK_TO_VSC);
        wchar_t wbuf[32] = { 0 };
        if (sc != 0 && GetKeyNameTextW((LONG)(sc << 16), wbuf, 31) > 0) {
            WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, kname, 63, NULL, NULL);
        } else {
            snprintf(kname, sizeof(kname), "VK_%u", (unsigned int)kb->vk);
        }
    }
    strncat(out, kname, max_len - strlen(out) - 1);
}

static void reregister_all_keybinds(void) {
    if (!g_hWnd) return;
    for (int i = 0; i < 5; i++) {
        UnregisterHotKey(g_hWnd, 101 + i);
        if (g_keybinds[i].vk != 0) {
            RegisterHotKey(g_hWnd, 101 + i, g_keybinds[i].mods, g_keybinds[i].vk);
        }
    }
}

static void poll_keybind_capture(void) {
    if (g_listeningKeybind < 0 || g_listeningKeybind >= 5) return;
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
        g_listeningKeybind = -1;
        return;
    }
    UINT mods = 0;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
    if (GetAsyncKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;

    for (UINT vk = 8; vk <= 254; vk++) {
        if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) continue;
        if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT) continue;
        if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU) continue;
        if (vk == VK_LWIN || vk == VK_RWIN || vk == VK_ESCAPE) continue;
        if (GetAsyncKeyState((int)vk) & 0x8000) {
            g_keybinds[g_listeningKeybind].mods = mods;
            g_keybinds[g_listeningKeybind].vk = vk;
            g_keybinds[g_listeningKeybind].was_down = true;
            reregister_all_keybinds();
            g_listeningKeybind = -1;
            return;
        }
    }
}

static bool keybind_combo_down(const KeybindSlot* kb) {
    if (!kb || kb->vk == 0) return false;
    bool ctrl_req = (kb->mods & MOD_CONTROL) != 0;
    bool shift_req = (kb->mods & MOD_SHIFT) != 0;
    bool alt_req = (kb->mods & MOD_ALT) != 0;
    bool ctrl_down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift_down = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool alt_down = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    if (ctrl_req != ctrl_down || shift_req != shift_down || alt_req != alt_down) return false;
    return (GetAsyncKeyState((int)kb->vk) & 0x8000) != 0;
}

static void apply_hotkey_preset(int preset) {
    if (g_currentHotkeyPreset == preset && g_hWnd) return;
    g_currentHotkeyPreset = preset;
    if (preset == 1) { g_keybinds[0].mods = 0; g_keybinds[0].vk = VK_F10; }
    else if (preset == 2) { g_keybinds[0].mods = MOD_CONTROL | MOD_SHIFT; g_keybinds[0].vk = 'R'; }
    else if (preset == 3) { g_keybinds[0].mods = MOD_ALT; g_keybinds[0].vk = VK_F9; }
    reregister_all_keybinds();
}

static LRESULT CALLBACK OverlayWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);

            HBRUSH bgBrush = CreateSolidBrush(RGB(18, 20, 24));
            HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(70, 75, 90));
            SelectObject(hdc, bgBrush);
            SelectObject(hdc, borderPen);
            RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 18, 18);

            // Pulsing bright red REC dot
            HBRUSH redBrush = CreateSolidBrush(RGB(235, 40, 40));
            SelectObject(hdc, redBrush);
            SelectObject(hdc, GetStockObject(NULL_PEN));
            Ellipse(hdc, rc.left + 12, rc.top + 8, rc.left + 24, rc.top + 20);
            DeleteObject(redBrush);

            // Text
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(255, 255, 255));
            HFONT hFont = CreateFontA(14, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
            SelectObject(hdc, hFont);

            char text[64];
            snprintf(text, sizeof(text), "REC %02d:%02d:%02d | %d FPS", g_overlayHours, g_overlayMins, g_overlaySecs, g_overlayFps);
            TextOutA(hdc, rc.left + 30, rc.top + 6, text, (int)strlen(text));

            DeleteObject(hFont);
            DeleteObject(bgBrush);
            DeleteObject(borderPen);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        default:
            return DefWindowProcA(hWnd, msg, wParam, lParam);
    }
}

static volatile LONG g_updateState = 0;
static volatile LONG g_updateProgressPct = 0;
static char g_latestVersion[32] = "";
static bool g_updateAutoChecked = false;

static bool g_toastVisible = false;
static DWORD g_toastUntilTick = 0;
static char g_toastPath[512] = "";
static char g_toastFilename[160] = "";
static double g_toastSizeMb = 0.0;
static bool g_trayIconAdded = false;
static bool g_trayOpenFolderReq = false;
static bool g_trayIsRecording = false;
static bool g_trayIsPaused = false;
static int g_trayLang = 0;
static bool g_closeToTray = false;
static bool g_forceExit = false;
static bool g_showLiveCamPanel = true;

#define WM_LIFESCREEN_TRAY (WM_APP + 77)
#ifndef NIN_BALLOONUSERCLICK
#define NIN_BALLOONUSERCLICK (WM_USER + 5)
#endif
#define IDM_TRAY_OPEN 2001
#define IDM_TRAY_REC  2002
#define IDM_TRAY_PAUSE 2003
#define IDM_TRAY_FOLDER 2004
#define IDM_TRAY_EXIT 2005

static void ensure_tray_icon(void) {
    if (!g_hWnd || g_trayIconAdded) return;
    NOTIFYICONDATAW nid;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hWnd;
    nid.uID = 1001;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_LIFESCREEN_TRAY;
    nid.hIcon = (HICON)SendMessageW(g_hWnd, WM_GETICON, ICON_SMALL, 0);
    if (!nid.hIcon) nid.hIcon = LoadIconW(NULL, MAKEINTRESOURCEW(32512));
    wcsncpy(nid.szTip, L"LifeScreen Recorder", 127);
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        g_trayIconAdded = true;
    }
}

static void show_tray_context_menu(HWND hWnd) {
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return;
    const char* s_open = blood_tr_ptr(5, g_trayLang);
    const char* s_rec = g_trayIsRecording
        ? blood_tr_ptr(6, g_trayLang)
        : blood_tr_ptr(7, g_trayLang);
    const char* s_pause = g_trayIsPaused
        ? blood_tr_ptr(8, g_trayLang)
        : blood_tr_ptr(9, g_trayLang);
    const char* s_folder = blood_tr_ptr(10, g_trayLang);
    const char* s_exit = blood_tr_ptr(11, g_trayLang);

    wchar_t w_buf[128];
    MultiByteToWideChar(CP_UTF8, 0, s_open, -1, w_buf, 127);
    AppendMenuW(hMenu, MF_STRING, IDM_TRAY_OPEN, w_buf);
    SetMenuDefaultItem(hMenu, IDM_TRAY_OPEN, FALSE);
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    MultiByteToWideChar(CP_UTF8, 0, s_rec, -1, w_buf, 127);
    AppendMenuW(hMenu, MF_STRING, IDM_TRAY_REC, w_buf);
    MultiByteToWideChar(CP_UTF8, 0, s_pause, -1, w_buf, 127);
    AppendMenuW(hMenu, g_trayIsRecording ? MF_STRING : (MF_STRING | MF_GRAYED), IDM_TRAY_PAUSE, w_buf);
    MultiByteToWideChar(CP_UTF8, 0, s_folder, -1, w_buf, 127);
    AppendMenuW(hMenu, MF_STRING, IDM_TRAY_FOLDER, w_buf);
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    MultiByteToWideChar(CP_UTF8, 0, s_exit, -1, w_buf, 127);
    AppendMenuW(hMenu, MF_STRING, IDM_TRAY_EXIT, w_buf);

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hWnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hWnd, NULL);
    PostMessageW(hWnd, WM_NULL, 0, 0);
    DestroyMenu(hMenu);
}

static void reveal_file_in_explorer(const char* utf8_path, const char* fallback_dir) {
    if (utf8_path && utf8_path[0] != '\0') {
        wchar_t wpath[512] = { 0 };
        MultiByteToWideChar(CP_UTF8, 0, utf8_path, -1, wpath, 511);
        for (int i = 0; wpath[i]; i++) {
            if (wpath[i] == L'/') wpath[i] = L'\\';
        }
        if (GetFileAttributesW(wpath) != INVALID_FILE_ATTRIBUTES) {
            wchar_t args[600] = { 0 };
            _snwprintf(args, 599, L"/select,\"%ls\"", wpath);
            ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
            return;
        }
    }
    if (fallback_dir && fallback_dir[0] != '\0') {
        wchar_t wdir[512] = { 0 };
        MultiByteToWideChar(CP_UTF8, 0, fallback_dir, -1, wdir, 511);
        ShellExecuteW(NULL, L"open", wdir, NULL, NULL, SW_SHOWNORMAL);
    }
}

static void show_saved_recording_toast(const char* file_path, const char* fallback_dir, double size_mb, int lang) {
    g_toastPath[0] = '\0';
    g_toastFilename[0] = '\0';
    if (file_path && file_path[0] != '\0') {
        snprintf(g_toastPath, sizeof(g_toastPath), "%s", file_path);
        const char* base = file_path;
        for (const char* p = file_path; *p; p++) {
            if (*p == '\\' || *p == '/') base = p + 1;
        }
        snprintf(g_toastFilename, sizeof(g_toastFilename), "%s", base);
    } else if (fallback_dir && fallback_dir[0] != '\0') {
        snprintf(g_toastPath, sizeof(g_toastPath), "%s", fallback_dir);
        snprintf(g_toastFilename, sizeof(g_toastFilename), "%s", fallback_dir);
    }
    g_toastSizeMb = size_mb;
    g_toastVisible = true;
    g_toastUntilTick = GetTickCount() + 12000;

    if (!g_hWnd) return;
    NOTIFYICONDATAW nid;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hWnd;
    nid.uID = 1001;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_INFO;
    nid.uCallbackMessage = WM_LIFESCREEN_TRAY;
    nid.hIcon = (HICON)SendMessageW(g_hWnd, WM_GETICON, ICON_SMALL, 0);
    if (!nid.hIcon) nid.hIcon = LoadIconW(NULL, MAKEINTRESOURCEW(32512));
    wcsncpy(nid.szTip, L"LifeScreen Recorder", 127);

    const char* title_utf8 = blood_tr_ptr(12, lang);
    char body_utf8[256];
    snprintf(body_utf8, sizeof(body_utf8), "%s (%.1f MB) - %s",
        g_toastFilename[0] ? g_toastFilename : "video",
        size_mb,
        blood_tr_ptr(13, lang));
    MultiByteToWideChar(CP_UTF8, 0, title_utf8, -1, nid.szInfoTitle, 63);
    MultiByteToWideChar(CP_UTF8, 0, body_utf8, -1, nid.szInfo, 255);
    nid.dwInfoFlags = NIIF_INFO;
    nid.uTimeout = 8000;

    if (!g_trayIconAdded) {
        if (Shell_NotifyIconW(NIM_ADD, &nid)) {
            g_trayIconAdded = true;
        }
    } else {
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

static void parse_semver_str(const char* s, int* maj, int* min, int* pat) {
    *maj = 0; *min = 0; *pat = 0;
    if (!s) return;
    while (*s == 'v' || *s == 'V' || *s == ' ') s++;
    sscanf(s, "%d.%d.%d", maj, min, pat);
}

static int compare_semver_str(const char* a, const char* b) {
    if (!a) a = "";
    if (!b) b = "";
    return blood_ui_semver_cmp((const uint8_t*)a, strlen(a), (const uint8_t*)b, strlen(b));
}

static DWORD WINAPI update_check_thread_proc(LPVOID param) {
    (void)param;
    char found_ver[32] = { 0 };
    HINTERNET hSession = WinHttpOpen(L"LifeScreen-Updater/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (hSession) {
        WinHttpSetTimeouts(hSession, 8000, 8000, 8000, 10000);
        HINTERNET hConn = WinHttpConnect(hSession, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (hConn) {
            HINTERNET hReq = WinHttpOpenRequest(hConn, L"HEAD", L"/lifescreen-recorder/Code/releases/latest", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
            if (hReq) {
                DWORD disable_redir = WINHTTP_DISABLE_REDIRECTS;
                WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &disable_redir, sizeof(disable_redir));
                if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                    WinHttpReceiveResponse(hReq, NULL)) {
                    wchar_t loc[512] = { 0 };
                    DWORD loc_sz = sizeof(loc);
                    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc, &loc_sz, WINHTTP_NO_HEADER_INDEX)) {
                        char loc_utf8[512] = { 0 };
                        WideCharToMultiByte(CP_UTF8, 0, loc, -1, loc_utf8, 511, NULL, NULL);
                        const char* tag = strstr(loc_utf8, "/tag/");
                        if (tag) {
                            tag += 5;
                            if (*tag == 'v' || *tag == 'V') tag++;
                            int j = 0;
                            while (tag[j] && tag[j] != '?' && tag[j] != '#' && tag[j] != '/' && j < 30) {
                                found_ver[j] = tag[j];
                                j++;
                            }
                            found_ver[j] = '\0';
                        }
                    }
                }
                WinHttpCloseHandle(hReq);
            }
            WinHttpCloseHandle(hConn);
        }
        WinHttpCloseHandle(hSession);
    }

    if (found_ver[0] != '\0') {
        snprintf(g_latestVersion, sizeof(g_latestVersion), "%s", found_ver);
        if (compare_semver_str(found_ver, LIFESCREEN_VERSION) > 0) {
            InterlockedExchange(&g_updateState, 3);
        } else {
            InterlockedExchange(&g_updateState, 2);
        }
    } else {
        InterlockedExchange(&g_updateState, 6);
    }
    return 0;
}

static void start_update_check(void) {
    LONG cur = InterlockedCompareExchange(&g_updateState, 1, 0);
    if (cur == 2 || cur == 3 || cur == 6) {
        InterlockedExchange(&g_updateState, 1);
    } else if (cur != 0) {
        return;
    }
    HANDLE h = CreateThread(NULL, 0, update_check_thread_proc, NULL, 0, NULL);
    if (h) CloseHandle(h);
    else InterlockedExchange(&g_updateState, 6);
}

static void open_latest_release_page(void) {
    wchar_t url[256] = { 0 };
    _snwprintf(url, 255, L"https:%lsgithub.com/lifescreen-recorder/Code/releases/latest", L"/" L"/");
    ShellExecuteW(NULL, L"open", url, NULL, NULL, SW_SHOWNORMAL);
}

static DWORD WINAPI update_download_thread_proc(LPVOID param) {
    (void)param;
    InterlockedExchange(&g_updateProgressPct, 0);
    char ver[32] = { 0 };
    snprintf(ver, sizeof(ver), "%s", g_latestVersion);
    if (ver[0] == '\0') {
        open_latest_release_page();
        InterlockedExchange(&g_updateState, 6);
        return 0;
    }

    wchar_t wver[32] = { 0 };
    MultiByteToWideChar(CP_UTF8, 0, ver, -1, wver, 31);
    wchar_t req_path[256] = { 0 };
    _snwprintf(req_path, 255, L"/lifescreen-recorder/Code/releases/download/v%ls/lifescreen-windows-x64-installer.exe", wver);

    wchar_t temp_dir[MAX_PATH] = { 0 };
    GetTempPathW(MAX_PATH, temp_dir);
    wchar_t out_path[MAX_PATH] = { 0 };
    _snwprintf(out_path, MAX_PATH - 1, L"%lsLifeScreen_Update_%ls.exe", temp_dir, wver);

    bool ok = false;
    HINTERNET hSession = WinHttpOpen(L"LifeScreen-Updater/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (hSession) {
        WinHttpSetTimeouts(hSession, 15000, 15000, 15000, 60000);
        HINTERNET hConn = WinHttpConnect(hSession, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (hConn) {
            HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", req_path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
            if (hReq) {
                DWORD redir_policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
                WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redir_policy, sizeof(redir_policy));
                if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                    WinHttpReceiveResponse(hReq, NULL)) {
                    DWORD status_code = 0;
                    DWORD status_sz = sizeof(status_code);
                    WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_sz, WINHTTP_NO_HEADER_INDEX);
                    if (status_code == 200) {
                        DWORD total_len = 0;
                        DWORD len_sz = sizeof(total_len);
                        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &total_len, &len_sz, WINHTTP_NO_HEADER_INDEX);
                        HANDLE hFile = CreateFileW(out_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
                        if (hFile != INVALID_HANDLE_VALUE) {
                            DWORD downloaded = 0;
                            uint8_t buf[32768];
                            DWORD avail = 0;
                            while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                                DWORD to_read = avail < sizeof(buf) ? avail : (DWORD)sizeof(buf);
                                DWORD did_read = 0;
                                if (!WinHttpReadData(hReq, buf, to_read, &did_read) || did_read == 0) break;
                                DWORD written = 0;
                                WriteFile(hFile, buf, did_read, &written, NULL);
                                downloaded += did_read;
                                if (total_len > 0) {
                                    LONG pct = (LONG)(((uint64_t)downloaded * 100ULL) / (uint64_t)total_len);
                                    if (pct > 100) pct = 100;
                                    InterlockedExchange(&g_updateProgressPct, pct);
                                }
                            }
                            CloseHandle(hFile);
                            if (downloaded > 100000) {
                                ok = true;
                            }
                        }
                    }
                }
                WinHttpCloseHandle(hReq);
            }
            WinHttpCloseHandle(hConn);
        }
        WinHttpCloseHandle(hSession);
    }

    if (ok) {
        InterlockedExchange(&g_updateProgressPct, 100);
        InterlockedExchange(&g_updateState, 5);
        ShellExecuteW(NULL, L"open", out_path, NULL, NULL, SW_SHOWNORMAL);
        g_forceExit = true;
        if (g_hWnd) PostMessageW(g_hWnd, WM_CLOSE, 0, 0);
    } else {
        open_latest_release_page();
        InterlockedExchange(&g_updateState, 3);
    }
    return 0;
}

static void start_update_download(void) {
    LONG st = InterlockedCompareExchange(&g_updateState, 4, 3);
    if (st != 3) return;
    HANDLE h = CreateThread(NULL, 0, update_download_thread_proc, NULL, 0, NULL);
    if (h) CloseHandle(h);
    else InterlockedExchange(&g_updateState, 3);
}

static LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) {
        return true;
    }

    switch (msg) {
        case WM_LIFESCREEN_TRAY:
            if (lParam == NIN_BALLOONUSERCLICK) {
                reveal_file_in_explorer(g_toastPath, NULL);
            } else if (lParam == WM_LBUTTONDBLCLK || lParam == WM_LBUTTONUP) {
                ShowWindow(hWnd, SW_SHOW);
                ShowWindow(hWnd, SW_RESTORE);
                SetForegroundWindow(hWnd);
            } else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                show_tray_context_menu(hWnd);
            }
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDM_TRAY_OPEN:
                    ShowWindow(hWnd, SW_SHOW);
                    ShowWindow(hWnd, SW_RESTORE);
                    SetForegroundWindow(hWnd);
                    return 0;
                case IDM_TRAY_REC:
                    g_hotkey_start_triggered = true;
                    return 0;
                case IDM_TRAY_PAUSE:
                    g_hotkey_pause_triggered = true;
                    return 0;
                case IDM_TRAY_FOLDER:
                    g_trayOpenFolderReq = true;
                    return 0;
                case IDM_TRAY_EXIT:
                    g_forceExit = true;
                    PostMessageW(hWnd, WM_CLOSE, 0, 0);
                    return 0;
            }
            break;
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = (MINMAXINFO*)lParam;
            mmi->ptMinTrackSize.x = 940;
            mmi->ptMinTrackSize.y = 620;
            return 0;
        }
        case WM_SIZE:
            if (g_pd3dDevice != NULL && wParam != SIZE_MINIMIZED) {
                cleanup_render_target();
                g_pSwapChain->ResizeBuffers(0, (UINT)LOWORD(lParam), (UINT)HIWORD(lParam), DXGI_FORMAT_UNKNOWN, 0);
                create_render_target();
            }
            return 0;
        case WM_HOTKEY:
            if (wParam == 101) g_hotkey_start_triggered = true;
            if (wParam == 102) g_hotkey_pause_triggered = true;
            if (wParam == 103) g_hotkey_stream_triggered = true;
            if (wParam == 104) g_hotkey_shot_region_triggered = true;
            if (wParam == 105) g_hotkey_shot_full_triggered = true;
            return 0;
        case WM_SYSCOMMAND:
            if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
            break;
        case WM_CLOSE:
            if (g_closeToTray && !g_forceExit) {
                ensure_tray_icon();
                ShowWindow(hWnd, SW_HIDE);
                return 0;
            }
            DestroyWindow(hWnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            g_bExitRequested = true;
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

static bool g_hasIconFont = false;
static int g_uiTheme = 0;

static const char* ic(const char* icon_utf8, const char* label) {
    static char bufs[12][256];
    static int idx = 0;
    char* b = bufs[idx];
    idx = (idx + 1) % 12;
    if (g_hasIconFont && icon_utf8 && icon_utf8[0] != '\0') {
        snprintf(b, 256, "%s  %s", icon_utf8, label ? label : "");
        return b;
    }
    return label ? label : "";
}

static ImVec4 theme_card_bg(void) {
    return u32_to_imvec4(blood_ui_theme_color_u32(g_uiTheme, 0));
}

static ImVec4 theme_accent_color(void) {
    return u32_to_imvec4(blood_ui_theme_color_u32(g_uiTheme, 1));
}

static ImVec4 theme_section_color(void) {
    return u32_to_imvec4(blood_ui_theme_color_u32(g_uiTheme, 2));
}

static void sync_dwm_titlebar_theme(HWND hwnd, bool dark) {
    if (!hwnd) return;
    BOOL use_dark = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20, &use_dark, sizeof(use_dark));
    DwmSetWindowAttribute(hwnd, 19, &use_dark, sizeof(use_dark));
}

static void apply_studio_theme(int theme_idx) {
    g_uiTheme = theme_idx % 3;
    ImGuiStyle& style = ImGui::GetStyle();
    ImVec4* colors = style.Colors;

    style.WindowRounding    = 8.0f;
    style.ChildRounding     = 10.0f;
    style.FrameRounding     = 6.0f;
    style.PopupRounding     = 8.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding      = 6.0f;
    style.TabRounding       = 6.0f;

    style.WindowBorderSize  = 0.0f;
    style.ChildBorderSize   = 1.0f;
    style.FrameBorderSize   = 1.0f;
    style.PopupBorderSize   = 1.0f;
    style.GrabMinSize       = 10.0f;
    style.ScrollbarSize     = 12.0f;

    style.WindowPadding     = ImVec2(14.0f, 12.0f);
    style.FramePadding      = ImVec2(10.0f, 6.0f);
    style.ItemSpacing       = ImVec2(8.0f, 7.0f);
    style.ItemInnerSpacing  = ImVec2(6.0f, 5.0f);
    style.CellPadding       = ImVec2(8.0f, 5.0f);

    if (g_uiTheme == 2) {
        colors[ImGuiCol_Text]                  = ImVec4(0.08f, 0.11f, 0.18f, 1.00f);
        colors[ImGuiCol_TextDisabled]          = ImVec4(0.42f, 0.47f, 0.56f, 1.00f);
        colors[ImGuiCol_WindowBg]              = ImVec4(0.95f, 0.96f, 0.98f, 1.00f);
        colors[ImGuiCol_ChildBg]               = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
        colors[ImGuiCol_PopupBg]               = ImVec4(1.00f, 1.00f, 1.00f, 0.99f);
        colors[ImGuiCol_Border]                = ImVec4(0.84f, 0.87f, 0.92f, 1.00f);
        colors[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        colors[ImGuiCol_FrameBg]               = ImVec4(0.94f, 0.96f, 0.98f, 1.00f);
        colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.89f, 0.92f, 0.97f, 1.00f);
        colors[ImGuiCol_FrameBgActive]         = ImVec4(0.83f, 0.88f, 0.96f, 1.00f);
        colors[ImGuiCol_TitleBg]               = ImVec4(0.92f, 0.94f, 0.97f, 1.00f);
        colors[ImGuiCol_TitleBgActive]         = ImVec4(0.88f, 0.91f, 0.96f, 1.00f);
        colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.92f, 0.94f, 0.97f, 1.00f);
        colors[ImGuiCol_MenuBarBg]             = ImVec4(0.93f, 0.95f, 0.98f, 1.00f);
        colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.94f, 0.95f, 0.97f, 0.80f);
        colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.74f, 0.78f, 0.85f, 1.00f);
        colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.62f, 0.68f, 0.78f, 1.00f);
        colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.48f, 0.56f, 0.68f, 1.00f);
        colors[ImGuiCol_CheckMark]             = ImVec4(0.15f, 0.39f, 0.92f, 1.00f);
        colors[ImGuiCol_SliderGrab]            = ImVec4(0.15f, 0.39f, 0.92f, 1.00f);
        colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.11f, 0.31f, 0.82f, 1.00f);
        colors[ImGuiCol_Button]                = ImVec4(0.90f, 0.93f, 0.97f, 1.00f);
        colors[ImGuiCol_ButtonHovered]         = ImVec4(0.83f, 0.88f, 0.96f, 1.00f);
        colors[ImGuiCol_ButtonActive]          = ImVec4(0.76f, 0.83f, 0.94f, 1.00f);
        colors[ImGuiCol_Header]                = ImVec4(0.86f, 0.91f, 0.98f, 1.00f);
        colors[ImGuiCol_HeaderHovered]         = ImVec4(0.78f, 0.86f, 0.97f, 1.00f);
        colors[ImGuiCol_HeaderActive]          = ImVec4(0.70f, 0.81f, 0.96f, 1.00f);
        colors[ImGuiCol_Separator]             = ImVec4(0.85f, 0.88f, 0.93f, 1.00f);
        colors[ImGuiCol_Tab]                   = ImVec4(0.91f, 0.93f, 0.97f, 1.00f);
        colors[ImGuiCol_TabHovered]            = ImVec4(0.82f, 0.88f, 0.97f, 1.00f);
        colors[ImGuiCol_TabActive]             = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
        colors[ImGuiCol_TabUnfocused]          = ImVec4(0.91f, 0.93f, 0.97f, 1.00f);
        colors[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.96f, 0.97f, 0.99f, 1.00f);
        colors[ImGuiCol_PlotHistogram]         = ImVec4(0.10f, 0.68f, 0.38f, 1.00f);
        colors[ImGuiCol_PlotHistogramHovered]  = ImVec4(0.14f, 0.78f, 0.45f, 1.00f);
        sync_dwm_titlebar_theme(g_hWnd, false);
    } else if (g_uiTheme == 1) {
        colors[ImGuiCol_Text]                  = ImVec4(0.95f, 0.94f, 0.99f, 1.00f);
        colors[ImGuiCol_TextDisabled]          = ImVec4(0.58f, 0.56f, 0.70f, 1.00f);
        colors[ImGuiCol_WindowBg]              = ImVec4(0.06f, 0.05f, 0.11f, 1.00f);
        colors[ImGuiCol_ChildBg]               = ImVec4(0.09f, 0.08f, 0.16f, 1.00f);
        colors[ImGuiCol_PopupBg]               = ImVec4(0.10f, 0.09f, 0.18f, 0.98f);
        colors[ImGuiCol_Border]                = ImVec4(0.22f, 0.19f, 0.34f, 0.95f);
        colors[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        colors[ImGuiCol_FrameBg]               = ImVec4(0.14f, 0.12f, 0.23f, 1.00f);
        colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.19f, 0.16f, 0.31f, 1.00f);
        colors[ImGuiCol_FrameBgActive]         = ImVec4(0.25f, 0.21f, 0.40f, 1.00f);
        colors[ImGuiCol_TitleBg]               = ImVec4(0.07f, 0.06f, 0.13f, 1.00f);
        colors[ImGuiCol_TitleBgActive]         = ImVec4(0.11f, 0.09f, 0.20f, 1.00f);
        colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.07f, 0.06f, 0.13f, 1.00f);
        colors[ImGuiCol_MenuBarBg]             = ImVec4(0.09f, 0.08f, 0.16f, 1.00f);
        colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.07f, 0.06f, 0.12f, 0.60f);
        colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.26f, 0.22f, 0.39f, 1.00f);
        colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.35f, 0.29f, 0.52f, 1.00f);
        colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.45f, 0.37f, 0.66f, 1.00f);
        colors[ImGuiCol_CheckMark]             = ImVec4(0.68f, 0.42f, 1.00f, 1.00f);
        colors[ImGuiCol_SliderGrab]            = ImVec4(0.66f, 0.38f, 0.98f, 1.00f);
        colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.78f, 0.54f, 1.00f, 1.00f);
        colors[ImGuiCol_Button]                = ImVec4(0.16f, 0.14f, 0.27f, 1.00f);
        colors[ImGuiCol_ButtonHovered]         = ImVec4(0.23f, 0.19f, 0.38f, 1.00f);
        colors[ImGuiCol_ButtonActive]          = ImVec4(0.29f, 0.24f, 0.48f, 1.00f);
        colors[ImGuiCol_Header]                = ImVec4(0.19f, 0.16f, 0.32f, 1.00f);
        colors[ImGuiCol_HeaderHovered]         = ImVec4(0.26f, 0.22f, 0.43f, 1.00f);
        colors[ImGuiCol_HeaderActive]          = ImVec4(0.32f, 0.27f, 0.52f, 1.00f);
        colors[ImGuiCol_Separator]             = ImVec4(0.22f, 0.19f, 0.34f, 0.90f);
        colors[ImGuiCol_Tab]                   = ImVec4(0.09f, 0.08f, 0.16f, 1.00f);
        colors[ImGuiCol_TabHovered]            = ImVec4(0.20f, 0.16f, 0.34f, 1.00f);
        colors[ImGuiCol_TabActive]             = ImVec4(0.18f, 0.15f, 0.31f, 1.00f);
        colors[ImGuiCol_TabUnfocused]          = ImVec4(0.08f, 0.07f, 0.14f, 1.00f);
        colors[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.13f, 0.11f, 0.23f, 1.00f);
        colors[ImGuiCol_PlotHistogram]         = ImVec4(0.22f, 0.84f, 0.56f, 1.00f);
        colors[ImGuiCol_PlotHistogramHovered]  = ImVec4(0.30f, 0.92f, 0.64f, 1.00f);
        sync_dwm_titlebar_theme(g_hWnd, true);
    } else {
        colors[ImGuiCol_Text]                  = ImVec4(0.94f, 0.96f, 0.99f, 1.00f);
        colors[ImGuiCol_TextDisabled]          = ImVec4(0.55f, 0.61f, 0.70f, 1.00f);
        colors[ImGuiCol_WindowBg]              = ImVec4(0.05f, 0.07f, 0.10f, 1.00f);
        colors[ImGuiCol_ChildBg]               = ImVec4(0.08f, 0.11f, 0.15f, 1.00f);
        colors[ImGuiCol_PopupBg]               = ImVec4(0.09f, 0.12f, 0.17f, 0.98f);
        colors[ImGuiCol_Border]                = ImVec4(0.17f, 0.22f, 0.29f, 0.95f);
        colors[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        colors[ImGuiCol_FrameBg]               = ImVec4(0.12f, 0.16f, 0.22f, 1.00f);
        colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.16f, 0.21f, 0.29f, 1.00f);
        colors[ImGuiCol_FrameBgActive]         = ImVec4(0.20f, 0.27f, 0.37f, 1.00f);
        colors[ImGuiCol_TitleBg]               = ImVec4(0.06f, 0.08f, 0.11f, 1.00f);
        colors[ImGuiCol_TitleBgActive]         = ImVec4(0.09f, 0.12f, 0.16f, 1.00f);
        colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.06f, 0.08f, 0.11f, 1.00f);
        colors[ImGuiCol_MenuBarBg]             = ImVec4(0.08f, 0.10f, 0.14f, 1.00f);
        colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.06f, 0.08f, 0.11f, 0.60f);
        colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.21f, 0.26f, 0.34f, 1.00f);
        colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.28f, 0.35f, 0.45f, 1.00f);
        colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.35f, 0.43f, 0.55f, 1.00f);
        colors[ImGuiCol_CheckMark]             = ImVec4(0.22f, 0.74f, 0.98f, 1.00f);
        colors[ImGuiCol_SliderGrab]            = ImVec4(0.22f, 0.74f, 0.98f, 1.00f);
        colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.42f, 0.82f, 1.00f, 1.00f);
        colors[ImGuiCol_Button]                = ImVec4(0.14f, 0.19f, 0.26f, 1.00f);
        colors[ImGuiCol_ButtonHovered]         = ImVec4(0.19f, 0.26f, 0.35f, 1.00f);
        colors[ImGuiCol_ButtonActive]          = ImVec4(0.24f, 0.32f, 0.44f, 1.00f);
        colors[ImGuiCol_Header]                = ImVec4(0.15f, 0.21f, 0.29f, 1.00f);
        colors[ImGuiCol_HeaderHovered]         = ImVec4(0.20f, 0.28f, 0.38f, 1.00f);
        colors[ImGuiCol_HeaderActive]          = ImVec4(0.24f, 0.34f, 0.46f, 1.00f);
        colors[ImGuiCol_Separator]             = ImVec4(0.17f, 0.22f, 0.29f, 0.90f);
        colors[ImGuiCol_Tab]                   = ImVec4(0.08f, 0.11f, 0.15f, 1.00f);
        colors[ImGuiCol_TabHovered]            = ImVec4(0.16f, 0.22f, 0.30f, 1.00f);
        colors[ImGuiCol_TabActive]             = ImVec4(0.14f, 0.20f, 0.28f, 1.00f);
        colors[ImGuiCol_TabUnfocused]          = ImVec4(0.07f, 0.09f, 0.13f, 1.00f);
        colors[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.11f, 0.15f, 0.21f, 1.00f);
        colors[ImGuiCol_PlotHistogram]         = ImVec4(0.18f, 0.80f, 0.46f, 1.00f);
        colors[ImGuiCol_PlotHistogramHovered]  = ImVec4(0.24f, 0.88f, 0.54f, 1.00f);
        sync_dwm_titlebar_theme(g_hWnd, true);
    }
}

static void setup_modern_dark_theme(void) {
    apply_studio_theme(0);
}

bool imgui_window_create(int width, int height, const char* title) {
    HINSTANCE hInst = GetModuleHandle(NULL);
    HICON hEmbeddedIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    if (!hEmbeddedIcon) {
        hEmbeddedIcon = (HICON)LoadImageW(NULL, L"resources\\icon.ico", IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
    }
    if (!hEmbeddedIcon) {
        hEmbeddedIcon = (HICON)LoadImageW(NULL, L"..\\resources\\icon.ico", IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
    }

    WNDCLASSEXW wc = {
        sizeof(WNDCLASSEXW),
        CS_CLASSDC,
        WndProc,
        0L, 0L,
        hInst,
        hEmbeddedIcon,
        LoadCursor(NULL, IDC_ARROW),
        NULL, NULL,
        L"LifeScreenRecorderClass",
        hEmbeddedIcon
    };
    RegisterClassExW(&wc);

    RECT wr = { 0, 0, width, height };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);

    int screen_w = GetSystemMetrics(SM_CXSCREEN);
    int screen_h = GetSystemMetrics(SM_CYSCREEN);
    int win_w = wr.right - wr.left;
    int win_h = wr.bottom - wr.top;
    int pos_x = (screen_w - win_w) / 2;
    int pos_y = (screen_h - win_h) / 2;

    char full_title[128] = { 0 };
    snprintf(full_title, sizeof(full_title), "%s v" LIFESCREEN_VERSION, title ? title : "LifeScreen Recorder");
    wchar_t title_w[128] = { 0 };
    MultiByteToWideChar(CP_UTF8, 0, full_title, -1, title_w, 127);

    g_hWnd = CreateWindowW(
        wc.lpszClassName,
        title_w,
        WS_OVERLAPPEDWINDOW,
        pos_x, pos_y, win_w, win_h,
        NULL, NULL, wc.hInstance, NULL
    );

    if (!g_hWnd) return false;

    // Load custom LifeScreen Cat Icon from resources if present
    HICON hIcon = (HICON)LoadImageW(NULL, L"resources\\icon.ico", IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
    if (!hIcon) {
        hIcon = (HICON)LoadImageW(NULL, L"..\\resources\\icon.ico", IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
    }
    if (hIcon) {
        SendMessageW(g_hWnd, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
        SendMessageW(g_hWnd, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
    }

    // Create On-Screen Recording Overlay Window (Topmost, Layered, Click-Through)
    WNDCLASSA owc = { 0 };
    owc.lpfnWndProc = OverlayWndProc;
    owc.hInstance = GetModuleHandle(NULL);
    owc.lpszClassName = "LifeScreenOverlayClass";
    RegisterClassA(&owc);

    int overlay_w = 210;
    int overlay_h = 32;
    int overlay_x = screen_w - overlay_w - 20;
    int overlay_y = 20;

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

    g_hOverlayWnd = CreateWindowExA(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
        "LifeScreenOverlayClass", "LifeScreen Overlay",
        WS_POPUP,
        overlay_x, overlay_y, overlay_w, overlay_h,
        NULL, NULL, owc.hInstance, NULL
    );
    if (g_hOverlayWnd) {
        SetLayeredWindowAttributes(g_hOverlayWnd, 0, 235, LWA_ALPHA);
        SetWindowDisplayAffinity(g_hOverlayWnd, WDA_EXCLUDEFROMCAPTURE);
    }

    // Direct3D 11 & SwapChain Setup
    DXGI_SWAP_CHAIN_DESC sd;
    ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = g_hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = (DXGI_SWAP_EFFECT)4;

    UINT createDeviceFlags = 0;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        NULL,
        D3D_DRIVER_TYPE_HARDWARE,
        NULL,
        createDeviceFlags,
        featureLevelArray, 2,
        D3D11_SDK_VERSION,
        &sd,
        &g_pSwapChain,
        &g_pd3dDevice,
        &featureLevel,
        &g_pd3dDeviceContext
    );

    if (hr != S_OK) {
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = D3D11CreateDeviceAndSwapChain(
            NULL,
            D3D_DRIVER_TYPE_HARDWARE,
            NULL,
            createDeviceFlags,
            featureLevelArray, 2,
            D3D11_SDK_VERSION,
            &sd,
            &g_pSwapChain,
            &g_pd3dDevice,
            &featureLevel,
            &g_pd3dDeviceContext
        );
    }

    if (hr != S_OK) return false;

    create_render_target();

    apply_hotkey_preset(0);
    reregister_all_keybinds();

    // Initialize ImGui
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    // Load primary UI font (Latin, Extended Latin for DE/FR/PL, Cyrillic for UK)
    // ImGui 1.92+ uses dynamic on-demand glyph baking when glyph_ranges is NULL.
    const char* font_paths[] = {
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
        "C:\\Windows\\Fonts\\tahoma.ttf",
    };

    bool font_loaded = false;
    for (int i = 0; i < 3; i++) {
        if (GetFileAttributesA(font_paths[i]) != INVALID_FILE_ATTRIBUTES) {
            if (io.Fonts->AddFontFromFileTTF(font_paths[i], 18.0f, NULL, NULL)) {
                font_loaded = true;
                break;
            }
        }
    }
    if (!font_loaded) {
        io.Fonts->AddFontDefault();
    } else {
        const char* icon_paths[] = {
            "C:\\Windows\\Fonts\\SegoeIcons.ttf",
            "C:\\Windows\\Fonts\\segmdl2.ttf",
        };
        for (int i = 0; i < 2; i++) {
            if (GetFileAttributesA(icon_paths[i]) != INVALID_FILE_ATTRIBUTES) {
                ImFontConfig icon_cfg;
                icon_cfg.MergeMode = true;
                icon_cfg.GlyphMinAdvanceX = 16.0f;
                icon_cfg.GlyphOffset = ImVec2(0.0f, 1.5f);
                if (io.Fonts->AddFontFromFileTTF(icon_paths[i], 16.0f, &icon_cfg, NULL)) {
                    g_hasIconFont = true;
                    break;
                }
            }
        }
        const char* fallback_fonts[] = {
            "C:\\Windows\\Fonts\\msyh.ttc",
            "C:\\Windows\\Fonts\\msjh.ttc",
            "C:\\Windows\\Fonts\\msgothic.ttc",
            "C:\\Windows\\Fonts\\malgun.ttf",
            "C:\\Windows\\Fonts\\Nirmala.ttc",
            "C:\\Windows\\Fonts\\arial.ttf",
        };
        for (int i = 0; i < 6; i++) {
            if (GetFileAttributesA(fallback_fonts[i]) != INVALID_FILE_ATTRIBUTES) {
                ImFontConfig merge_cfg;
                merge_cfg.MergeMode = true;
                io.Fonts->AddFontFromFileTTF(fallback_fonts[i], 18.0f, &merge_cfg, NULL);
            }
        }
    }

    setup_modern_dark_theme();

    ImGui_ImplWin32_Init(g_hWnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    ensure_tray_icon();
    ShowWindow(g_hWnd, SW_SHOWDEFAULT);
    UpdateWindow(g_hWnd);

    return true;
}

bool imgui_window_poll_events(void) {
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0U, 0U, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (msg.message == WM_QUIT) {
            g_bExitRequested = true;
        }
    }
    return !g_bExitRequested;
}

void imgui_window_begin_frame(void) {
    if (g_hWnd && IsIconic(g_hWnd)) {
        g_skipCurrentFrameRender = true;
        return;
    }
    if (g_hWnd && GetForegroundWindow() != g_hWnd) {
        static DWORD s_lastBgFrameTick = 0;
        DWORD now = GetTickCount();
        DWORD bg_interval = g_isCurrentlyRecording ? 1000 : 200;
        if (now - s_lastBgFrameTick < bg_interval) {
            g_skipCurrentFrameRender = true;
            return;
        }
        s_lastBgFrameTick = now;
    }
    g_skipCurrentFrameRender = false;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
}

static void format_duration(double sec, char* buf, size_t buf_len) {
    int total_s = (int)sec;
    int h = total_s / 3600;
    int m = (total_s % 3600) / 60;
    int s = total_s % 60;
    snprintf(buf, buf_len, "%02d:%02d:%02d", h, m, s);
}

struct UiLogEntry {
    char time_str[16];
    char text[256];
    ImVec4 color;
};

#define MAX_UI_LOGS 128
static UiLogEntry g_uiLogs[MAX_UI_LOGS];
static int g_uiLogCount = 0;
static bool g_uiLogsInitialized = false;
static int g_lastUiState = -1;

static void add_ui_log(const char* msg, ImVec4 color = ImVec4(0.85f, 0.88f, 0.92f, 1.0f)) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    if (g_uiLogCount >= MAX_UI_LOGS) {
        memmove(&g_uiLogs[0], &g_uiLogs[1], sizeof(UiLogEntry) * (MAX_UI_LOGS - 1));
        g_uiLogCount = MAX_UI_LOGS - 1;
    }
    snprintf(g_uiLogs[g_uiLogCount].time_str, sizeof(g_uiLogs[g_uiLogCount].time_str),
             "[%02d:%02d:%02d]", st.wHour, st.wMinute, st.wSecond);
    snprintf(g_uiLogs[g_uiLogCount].text, sizeof(g_uiLogs[g_uiLogCount].text), "%s", msg);
    g_uiLogs[g_uiLogCount].color = color;
    g_uiLogCount++;
}

static void clear_session_logs(void) {
    g_uiLogCount = 0;
}

static void draw_led_vu_meter(const char* id, float level, bool enabled, float width, float height) {
    ImGui::PushID(id);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    if (width <= 0.0f) width = ImGui::GetContentRegionAvail().x;
    if (height <= 0.0f) height = 22.0f;
    ImVec2 p1 = ImVec2(p0.x + width, p0.y + height);
    ImGui::Dummy(ImVec2(width, height));

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float clamped = enabled ? (level < 0.0f ? 0.0f : (level > 1.0f ? 1.0f : level)) : 0.0f;

    ImU32 meter_bg = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    ImU32 meter_bd = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_Border));
    ImU32 meter_txt = enabled
        ? ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_Text))
        : ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImU32 seg_col = ImGui::ColorConvertFloat4ToU32(ImVec4(
        ImGui::GetStyleColorVec4(ImGuiCol_ChildBg).x,
        ImGui::GetStyleColorVec4(ImGuiCol_ChildBg).y,
        ImGui::GetStyleColorVec4(ImGuiCol_ChildBg).z,
        0.65f));

    dl->AddRectFilled(p0, p1, meter_bg, 6.0f);
    dl->AddRect(p0, p1, meter_bd, 6.0f, 0, 1.0f);

    float pad = 3.0f;
    float inner_w = width - pad * 2.0f;
    float fill_w = inner_w * clamped;
    if (fill_w > 1.0f) {
        float g_end = inner_w * 0.70f;
        float a_end = inner_w * 0.90f;
        float y0 = p0.y + pad;
        float y1 = p1.y - pad;

        float w1 = (fill_w < g_end) ? fill_w : g_end;
        if (w1 > 0.5f) {
            dl->AddRectFilled(ImVec2(p0.x + pad, y0), ImVec2(p0.x + pad + w1, y1), IM_COL32(34, 197, 94, 235), 3.0f);
        }
        if (fill_w > g_end) {
            float x_start = p0.x + pad + g_end;
            float w2 = ((fill_w < a_end) ? fill_w : a_end) - g_end;
            if (w2 > 0.5f) {
                dl->AddRectFilled(ImVec2(x_start, y0), ImVec2(x_start + w2, y1), IM_COL32(234, 179, 8, 240), 2.0f);
            }
        }
        if (fill_w > a_end) {
            float x_start = p0.x + pad + a_end;
            float w3 = fill_w - a_end;
            if (w3 > 0.5f) {
                dl->AddRectFilled(ImVec2(x_start, y0), ImVec2(x_start + w3, y1), IM_COL32(239, 68, 68, 245), 2.0f);
            }
        }
    }

    int segs = 10;
    for (int s = 1; s < segs; s++) {
        float sx = p0.x + pad + (inner_w * (float)s / (float)segs);
        dl->AddLine(ImVec2(sx, p0.y + 2.0f), ImVec2(sx, p1.y - 2.0f), seg_col, 1.0f);
    }

    char pct_buf[16];
    snprintf(pct_buf, sizeof(pct_buf), "%d%%", (int)(clamped * 100.0f + 0.5f));
    ImVec2 tsz = ImGui::CalcTextSize(pct_buf);
    ImVec2 tpos = ImVec2(p0.x + (width - tsz.x) * 0.5f, p0.y + (height - tsz.y) * 0.5f);
    dl->AddText(tpos, meter_txt, pct_buf);

    ImGui::PopID();
}

static void draw_telemetry_badge(const char* id, const char* label, const char* value, ImVec4 accent_col, float width, float height) {
    ImGui::PushID(id);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1 = ImVec2(p0.x + width, p0.y + height);
    ImGui::Dummy(ImVec2(width, height));

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 bg_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    ImU32 bd_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_Border));
    ImU32 lbl_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    dl->AddRectFilled(p0, p1, bg_col, 6.0f);
    dl->AddRect(p0, p1, bd_col, 6.0f, 0, 1.0f);

    ImU32 acc_u32 = ImGui::ColorConvertFloat4ToU32(accent_col);
    dl->AddRectFilled(ImVec2(p0.x + 6.0f, p0.y + 8.0f), ImVec2(p0.x + 9.0f, p1.y - 8.0f), acc_u32, 1.5f);

    ImVec2 lsz = ImGui::CalcTextSize(label);
    ImVec2 vsz = ImGui::CalcTextSize(value);
    if (lsz.x + vsz.x + 32.0f <= width && height < 44.0f) {
        float tx = p0.x + 16.0f;
        float ty = p0.y + (height - vsz.y) * 0.5f;
        dl->AddText(ImVec2(tx, ty), lbl_col, label);
        dl->AddText(ImVec2(tx + lsz.x + 6.0f, ty), acc_u32, value);
    } else {
        dl->AddText(ImVec2(p0.x + 16.0f, p0.y + 5.0f), lbl_col, label);
        dl->AddText(ImVec2(p0.x + 16.0f, p0.y + height - vsz.y - 5.0f), acc_u32, value);
    }

    ImGui::PopID();
}

extern "C" void imgui_camera_composite_d3d11(void* dest_texture, int screen_w, int screen_h) {
    if (!g_pd3dDevice || !g_pd3dDeviceContext || !dest_texture) return;
    camera_engine_composite_d3d11(g_pd3dDevice, g_pd3dDeviceContext, dest_texture, screen_w, screen_h);
}

extern "C" void imgui_camera_composite_sw_frame(uint8_t* dst_y, uint8_t* dst_uv, int stride_y, int stride_uv, int width, int height, bool is_nv12) {
    camera_engine_composite_sw_frame(dst_y, dst_uv, stride_y, stride_uv, width, height, is_nv12);
}

extern "C" bool imgui_camera_is_enabled(void) {
    CameraOverlayConfig cfg;
    camera_engine_get_settings(&cfg);
    return cfg.enabled;
}

static bool pick_overlay_file_dialog(char* out_path, size_t max_len, HWND owner) {
    wchar_t file_buf[512] = {0};
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = 511;
    ofn.lpstrFilter = L"Images & Overlays (*.png;*.gif;*.jpg;*.jpeg;*.bmp;*.webp)\0*.png;*.gif;*.jpg;*.jpeg;*.bmp;*.webp\0All Files (*.*)\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        WideCharToMultiByte(CP_UTF8, 0, file_buf, -1, out_path, (int)max_len, NULL, NULL);
        return true;
    }
    return false;
}

static void render_process_audio_controls(UiState* state, int lang) {
    const char* sys_modes[3] = {
        blood_tr_ptr(14, lang),
        blood_tr_ptr(15, lang),
        blood_tr_ptr(16, lang)
    };
    if (ImGui::Combo(blood_tr_ptr(17, lang), &state->sys_audio_mode, sys_modes, 3)) {
        if (state->sys_audio_mode != 0) refresh_audio_sessions();
        state->action_settings_changed = true;
    }
    if (state->sys_audio_mode != 1 && state->sys_audio_mode != 2) return;
    DWORD now_t = GetTickCount();
    if (now_t - g_lastAudioSessionRefresh > 2500 || g_audioSessionCount == 0) {
        refresh_audio_sessions();
        g_lastAudioSessionRefresh = now_t;
    }
    const char* auto_lbl = blood_tr_ptr(18, lang);
    char cur_proc_lbl[192];
    if (state->sys_target_pid == 0) {
        snprintf(cur_proc_lbl, sizeof(cur_proc_lbl), "%s", auto_lbl);
    } else {
        snprintf(cur_proc_lbl, sizeof(cur_proc_lbl), "PID %u", (unsigned int)state->sys_target_pid);
        for (int s = 0; s < g_audioSessionCount; s++) {
            if (g_audioSessions[s].valid && g_audioSessions[s].pid == state->sys_target_pid) {
                snprintf(cur_proc_lbl, sizeof(cur_proc_lbl), "%s (PID %u)", g_audioSessions[s].name, (unsigned int)g_audioSessions[s].pid);
                break;
            }
        }
    }
    if (ImGui::BeginCombo(blood_tr_ptr(19, lang), cur_proc_lbl)) {
        if (ImGui::Selectable(auto_lbl, state->sys_target_pid == 0)) {
            state->sys_target_pid = 0;
            state->action_settings_changed = true;
        }
        for (int s = 0; s < g_audioSessionCount; s++) {
            if (!g_audioSessions[s].valid) continue;
            char item_lbl[192];
            snprintf(item_lbl, sizeof(item_lbl), "%s (PID %u)", g_audioSessions[s].name, (unsigned int)g_audioSessions[s].pid);
            if (ImGui::Selectable(item_lbl, state->sys_target_pid == g_audioSessions[s].pid)) {
                state->sys_target_pid = g_audioSessions[s].pid;
                state->action_settings_changed = true;
            }
        }
        ImGui::EndCombo();
    }
}

static void render_camera_controls(UiState* state, int lang) {
    if (!state) return;

    camera_engine_init();
    state->camera_device_names = camera_engine_get_device_names();
    state->camera_device_count = camera_engine_get_device_count();

    float avail_w = ImGui::GetContentRegionAvail().x;
    float col_left_w = (avail_w > 560.0f) ? (avail_w * 0.58f) : avail_w;
    float col_right_w = (avail_w > 560.0f) ? (avail_w - col_left_w - 16.0f) : avail_w;

    ImGui::BeginGroup();
    ImGui::PushItemWidth(col_left_w - 20.0f);

    if (ImGui::Checkbox(
        blood_tr_ptr(20, lang),
        &state->camera_enabled)) {
        state->action_settings_changed = true;
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const char* source_types[3] = {
        blood_tr_ptr(21, lang),
        blood_tr_ptr(22, lang),
        blood_tr_ptr(23, lang)
    };

    ImGui::TextColored(theme_section_color(), "%s",
        blood_tr_ptr(24, lang));
    if (ImGui::Combo("##CamSourceType", &state->camera_source_type, source_types, 3)) {
        state->action_settings_changed = true;
    }

    if (state->camera_source_type == 0) {
        ImGui::TextDisabled("%s", blood_tr_ptr(25, lang));
        const char* cur_cam = (state->camera_device_count > 0 && state->camera_device_index < state->camera_device_count)
            ? state->camera_device_names[state->camera_device_index]
            : blood_tr_ptr(26, lang);

        float ref_btn_w = 78.0f;
        ImGui::SetNextItemWidth(col_left_w - ref_btn_w - 28.0f);
        if (ImGui::BeginCombo("##CamDeviceCombo", cur_cam)) {
            for (int i = 0; i < state->camera_device_count; i++) {
                bool is_sel = (state->camera_device_index == i);
                if (ImGui::Selectable(state->camera_device_names[i], is_sel)) {
                    state->camera_device_index = i;
                    state->action_settings_changed = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button(blood_tr_ptr(27, lang), ImVec2(ref_btn_w, 24.0f))) {
            camera_engine_refresh_devices();
            state->camera_device_names = camera_engine_get_device_names();
            state->camera_device_count = camera_engine_get_device_count();
        }
    } else if (state->camera_source_type == 2) {
        ImGui::TextDisabled("%s", blood_tr_ptr(28, lang));
        float browse_w = 68.0f;
        float reload_w = 68.0f;
        ImGui::SetNextItemWidth(col_left_w - browse_w - reload_w - 36.0f);
        if (ImGui::InputText("##CamWebUrl", state->camera_web_url, sizeof(state->camera_web_url))) {
            camera_engine_reload_web();
            state->action_settings_changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(blood_tr_ptr(29, lang), ImVec2(browse_w, 24.0f))) {
            if (pick_overlay_file_dialog(state->camera_web_url, sizeof(state->camera_web_url), g_hWnd)) {
                camera_engine_reload_web();
                state->action_settings_changed = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(blood_tr_ptr(30, lang), ImVec2(reload_w, 24.0f))) {
            camera_engine_reload_web();
        }
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::TextColored(theme_section_color(), "%s",
        blood_tr_ptr(31, lang));

    const int grid_map[3][3] = {
        { 3, 5, 2 },
        { 6, 8, 7 },
        { 1, 4, 0 }
    };
    const char* grid_lbl[3][3] = {
        { "TL##g", "TOP##g", "TR##g" },
        { "L##g",  "XY##g",  "R##g"  },
        { "BL##g", "BOT##g", "BR##g" }
    };
    for (int gy = 0; gy < 3; gy++) {
        for (int gx = 0; gx < 3; gx++) {
            if (gx > 0) ImGui::SameLine();
            int p_val = grid_map[gy][gx];
            bool active_p = (state->camera_position == p_val);
            if (active_p) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.52f, 0.92f, 1.0f));
            if (ImGui::Button(grid_lbl[gy][gx], ImVec2(48.0f, 22.0f))) {
                state->camera_position = p_val;
                if (p_val == 8) {
                    state->camera_pos_x = 0.50f;
                    state->camera_pos_y = 0.50f;
                }
                state->action_settings_changed = true;
            }
            if (active_p) ImGui::PopStyleColor();
        }
    }

    const char* pos_names[9] = {
        blood_tr_ptr(32, lang),
        blood_tr_ptr(33, lang),
        blood_tr_ptr(34, lang),
        blood_tr_ptr(35, lang),
        blood_tr_ptr(36, lang),
        blood_tr_ptr(37, lang),
        blood_tr_ptr(38, lang),
        blood_tr_ptr(39, lang),
        blood_tr_ptr(40, lang)
    };

    if (ImGui::Combo("##CamPosition", &state->camera_position, pos_names, 9)) {
        state->action_settings_changed = true;
    }

    if (state->camera_position == 8) {
        int px = (int)(state->camera_pos_x * 100.0f + 0.5f);
        int py = (int)(state->camera_pos_y * 100.0f + 0.5f);
        if (ImGui::SliderInt(blood_tr_ptr(41, lang), &px, 0, 100, "%d%%")) {
            state->camera_pos_x = (float)px / 100.0f;
            state->action_settings_changed = true;
        }
        if (ImGui::SliderInt(blood_tr_ptr(42, lang), &py, 0, 100, "%d%%")) {
            state->camera_pos_y = (float)py / 100.0f;
            state->action_settings_changed = true;
        }
    } else {
        if (ImGui::SliderInt(blood_tr_ptr(43, lang), &state->camera_margin_px, 0, 80, "%d px")) {
            state->action_settings_changed = true;
        }
    }

    int size_pct = (int)(state->camera_size_pct * 100.0f + 0.5f);
    if (ImGui::SliderInt(blood_tr_ptr(44, lang), &size_pct, 8, 65, "%d%%")) {
        state->camera_size_pct = (float)size_pct / 100.0f;
        state->action_settings_changed = true;
    }

    const char* shapes[3] = {
        blood_tr_ptr(45, lang),
        blood_tr_ptr(46, lang),
        blood_tr_ptr(47, lang)
    };

    ImGui::TextColored(theme_section_color(), "%s",
        blood_tr_ptr(48, lang));
    if (ImGui::Combo("##CamShape", &state->camera_shape, shapes, 3)) {
        state->action_settings_changed = true;
    }

    if (state->camera_shape == 1) {
        if (ImGui::SliderFloat(blood_tr_ptr(49, lang), &state->camera_corner_radius, 4.0f, 48.0f, "%.0f px")) {
            state->action_settings_changed = true;
        }
    }

    if (ImGui::SliderFloat(blood_tr_ptr(50, lang), &state->camera_border_thickness, 0.0f, 10.0f, "%.0f px")) {
        state->action_settings_changed = true;
    }

    const char* border_colors[7] = {
        blood_tr_ptr(51, lang),
        blood_tr_ptr(52, lang),
        blood_tr_ptr(53, lang),
        blood_tr_ptr(54, lang),
        blood_tr_ptr(55, lang),
        blood_tr_ptr(56, lang),
        blood_tr_ptr(57, lang)
    };
    const uint32_t border_col_values[7] = {
        0x0EA5E9FF, 0xA855F7FF, 0x10B981FF, 0xFFFFFFFF, 0xEF4444FF, 0xF59E0BFF, 0x00000000
    };

    int current_col_idx = 0;
    for (int ci = 0; ci < 7; ci++) {
        if (state->camera_border_color == border_col_values[ci]) {
            current_col_idx = ci;
            break;
        }
    }
    if (ImGui::Combo(blood_tr_ptr(58, lang), &current_col_idx, border_colors, 7)) {
        state->camera_border_color = border_col_values[current_col_idx];
        state->action_settings_changed = true;
    }

    int op_pct = (int)(state->camera_opacity * 100.0f + 0.5f);
    if (ImGui::SliderInt(blood_tr_ptr(59, lang), &op_pct, 15, 100, "%d%%")) {
        state->camera_opacity = (float)op_pct / 100.0f;
        state->action_settings_changed = true;
    }

    if (ImGui::Checkbox(blood_tr_ptr(60, lang), &state->camera_mirror)) {
        state->action_settings_changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Checkbox(blood_tr_ptr(61, lang), &state->camera_flip_vertical)) {
        state->action_settings_changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Checkbox(blood_tr_ptr(62, lang), &state->camera_glow)) {
        state->action_settings_changed = true;
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::TextColored(ImVec4(0.35f, 0.88f, 0.55f, 1.00f), "%s",
        blood_tr_ptr(63, lang));

    const char* color_presets[6] = {
        blood_tr_ptr(64, lang),
        blood_tr_ptr(65, lang),
        blood_tr_ptr(66, lang),
        blood_tr_ptr(67, lang),
        blood_tr_ptr(68, lang),
        blood_tr_ptr(69, lang)
    };
    if (ImGui::Combo(blood_tr_ptr(70, lang), &state->camera_color_filter, color_presets, 6)) {
        state->action_settings_changed = true;
    }

    int sharp_pct = (int)(state->camera_sharpness * 100.0f + 0.5f);
    if (ImGui::SliderInt(blood_tr_ptr(71, lang), &sharp_pct, 0, 100, "%d%%")) {
        state->camera_sharpness = (float)sharp_pct / 100.0f;
        state->action_settings_changed = true;
    }

    int denoise_pct = (int)(state->camera_denoise * 100.0f + 0.5f);
    if (ImGui::SliderInt(blood_tr_ptr(72, lang), &denoise_pct, 0, 100, "%d%%")) {
        state->camera_denoise = (float)denoise_pct / 100.0f;
        state->action_settings_changed = true;
    }

    int bri_pct = (int)(state->camera_brightness * 100.0f + (state->camera_brightness >= 0 ? 0.5f : -0.5f));
    if (ImGui::SliderInt(blood_tr_ptr(73, lang), &bri_pct, -50, 50, "%+d%%")) {
        state->camera_brightness = (float)bri_pct / 100.0f;
        state->action_settings_changed = true;
    }

    int con_pct = (int)(state->camera_contrast * 100.0f + 0.5f);
    if (ImGui::SliderInt(blood_tr_ptr(74, lang), &con_pct, 50, 180, "%d%%")) {
        state->camera_contrast = (float)con_pct / 100.0f;
        state->action_settings_changed = true;
    }

    int sat_pct = (int)(state->camera_saturation * 100.0f + 0.5f);
    if (ImGui::SliderInt(blood_tr_ptr(75, lang), &sat_pct, 0, 200, "%d%%")) {
        state->camera_saturation = (float)sat_pct / 100.0f;
        state->action_settings_changed = true;
    }

    int vig_pct = (int)(state->camera_vignette * 100.0f + 0.5f);
    if (ImGui::SliderInt(blood_tr_ptr(76, lang), &vig_pct, 0, 100, "%d%%")) {
        state->camera_vignette = (float)vig_pct / 100.0f;
        state->action_settings_changed = true;
    }

    if (ImGui::SmallButton(blood_tr_ptr(77, lang))) {
        state->camera_color_filter = 0;
        state->camera_sharpness = 0.25f;
        state->camera_denoise = 0.25f;
        state->camera_brightness = 0.0f;
        state->camera_contrast = 1.0f;
        state->camera_saturation = 1.0f;
        state->camera_vignette = 0.0f;
        state->action_settings_changed = true;
    }

    if (ImGui::Checkbox(
        blood_tr_ptr(78, lang),
        &state->camera_chroma_key)) {
        state->action_settings_changed = true;
    }

    if (state->camera_chroma_key) {
        int ch_idx = (state->camera_chroma_color == 0x0000FF) ? 1 : ((state->camera_chroma_color == 0xFF00FF) ? 2 : 0);
        const char* ch_cols[3] = {
            blood_tr_ptr(79, lang),
            blood_tr_ptr(80, lang),
            blood_tr_ptr(81, lang)
        };
        if (ImGui::Combo(blood_tr_ptr(82, lang), &ch_idx, ch_cols, 3)) {
            state->camera_chroma_color = (ch_idx == 1) ? 0x0000FF : ((ch_idx == 2) ? 0xFF00FF : 0x00FF00);
            state->action_settings_changed = true;
        }
        int sim_pct = (int)(state->camera_chroma_sim * 100.0f + 0.5f);
        if (ImGui::SliderInt(blood_tr_ptr(83, lang), &sim_pct, 5, 80, "%d%%")) {
            state->camera_chroma_sim = (float)sim_pct / 100.0f;
            state->action_settings_changed = true;
        }
    }

    ImGui::PopItemWidth();
    ImGui::EndGroup();

    if (avail_w > 560.0f) {
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextColored(ImVec4(0.24f, 0.66f, 1.00f, 1.00f), "%s",
            blood_tr_ptr(84, lang));
        ImGui::Spacing();

        void* cam_srv = NULL;
        int cam_w = 0, cam_h = 0;
        camera_engine_update_d3d11_preview(g_pd3dDevice, g_pd3dDeviceContext, &cam_srv, &cam_w, &cam_h);

        float p_box_w = col_right_w;
        float p_box_h = (p_box_w * 9.0f) / 16.0f;
        if (p_box_h > 240.0f) p_box_h = 240.0f;

        ImVec2 p_pos = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();

        dl->AddRectFilled(p_pos, ImVec2(p_pos.x + p_box_w, p_pos.y + p_box_h), 0xFF14171E, 6.0f);
        dl->AddRect(p_pos, ImVec2(p_pos.x + p_box_w, p_pos.y + p_box_h), 0xFF2A3448, 6.0f);

        if (cam_srv && cam_w > 0 && cam_h > 0) {
            float c_aspect = (state->camera_shape == 2) ? 1.0f : ((float)cam_w / (float)cam_h);
            float dr_w = p_box_w - 16.0f;
            float dr_h = dr_w / c_aspect;
            if (dr_h > p_box_h - 16.0f) {
                dr_h = p_box_h - 16.0f;
                dr_w = dr_h * c_aspect;
            }
            float off_x = p_pos.x + (p_box_w - dr_w) * 0.5f;
            float off_y = p_pos.y + (p_box_h - dr_h) * 0.5f;

            float u0 = state->camera_mirror ? 1.0f : 0.0f;
            float u1 = state->camera_mirror ? 0.0f : 1.0f;
            float v0 = state->camera_flip_vertical ? 1.0f : 0.0f;
            float v1 = state->camera_flip_vertical ? 0.0f : 1.0f;
            ImU32 tint = ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, state->camera_opacity));
            float rad = (state->camera_shape == 2) ? (dr_w * 0.5f) : ((state->camera_shape == 1) ? state->camera_corner_radius : 0.0f);

            if (state->camera_glow) {
                dl->AddRect(ImVec2(off_x - 3.0f, off_y - 3.0f), ImVec2(off_x + dr_w + 3.0f, off_y + dr_h + 3.0f), IM_COL32(14, 165, 233, 95), rad + 3.0f, 0, 5.0f);
            }
            dl->AddImageRounded((ImTextureID)(intptr_t)cam_srv, ImVec2(off_x, off_y), ImVec2(off_x + dr_w, off_y + dr_h), ImVec2(u0, v0), ImVec2(u1, v1), tint, rad);
            if (state->camera_border_thickness > 0.0f) {
                ImU32 b_col = IM_COL32((state->camera_border_color >> 24) & 0xFF, (state->camera_border_color >> 16) & 0xFF, (state->camera_border_color >> 8) & 0xFF, state->camera_border_color & 0xFF);
                dl->AddRect(ImVec2(off_x, off_y), ImVec2(off_x + dr_w, off_y + dr_h), b_col, rad, 0, state->camera_border_thickness);
            }
        } else {
            const char* off_text = blood_tr_ptr(85, lang);
            ImVec2 txt_sz = ImGui::CalcTextSize(off_text);
            dl->AddText(ImVec2(p_pos.x + (p_box_w - txt_sz.x) * 0.5f, p_pos.y + (p_box_h - txt_sz.y) * 0.5f), 0xFF64748B, off_text);
        }

        ImGui::Dummy(ImVec2(p_box_w, p_box_h));
        ImGui::Spacing();

        if (cam_w > 0 && cam_h > 0) {
            ImGui::TextColored(ImVec4(0.14f, 0.78f, 0.44f, 1.00f), "%s: %dx%d",
                blood_tr_ptr(86, lang), cam_w, cam_h);
        }
        ImGui::TextWrapped("%s",
            blood_tr_ptr(87, lang));

        ImGui::EndGroup();
    }
}

void imgui_window_render_ui(UiState* state) {
    int lang = state->language;
    bool is_recording = (state->state == 2 || state->state == 3);
    g_isCurrentlyRecording = is_recording;
    g_trayIsRecording = is_recording;
    g_trayIsPaused = (state->state == 3);
    g_trayLang = lang;
    g_closeToTray = state->close_to_tray;
    if (g_trayOpenFolderReq) {
        g_trayOpenFolderReq = false;
        state->action_open_folder_requested = true;
    }

    camera_engine_init();
    state->camera_device_names = camera_engine_get_device_names();
    state->camera_device_count = camera_engine_get_device_count();

    CameraOverlayConfig cam_cfg;
    cam_cfg.enabled = state->camera_enabled;
    cam_cfg.source_type = state->camera_source_type;
    cam_cfg.device_index = state->camera_device_index;
    cam_cfg.position = state->camera_position;
    cam_cfg.pos_x_pct = state->camera_pos_x;
    cam_cfg.pos_y_pct = state->camera_pos_y;
    cam_cfg.margin_px = state->camera_margin_px;
    cam_cfg.size_pct = state->camera_size_pct;
    cam_cfg.aspect_ratio = state->camera_aspect_ratio;
    cam_cfg.shape = state->camera_shape;
    cam_cfg.corner_radius = state->camera_corner_radius;
    cam_cfg.border_thickness = state->camera_border_thickness;
    cam_cfg.border_color = state->camera_border_color;
    cam_cfg.opacity = state->camera_opacity;
    cam_cfg.mirror = state->camera_mirror;
    cam_cfg.flip_vertical = state->camera_flip_vertical;
    cam_cfg.chroma_key = state->camera_chroma_key;
    cam_cfg.chroma_color = state->camera_chroma_color;
    cam_cfg.chroma_similarity = state->camera_chroma_sim;
    cam_cfg.chroma_smoothness = state->camera_chroma_smooth;
    cam_cfg.brightness = state->camera_brightness;
    cam_cfg.contrast = state->camera_contrast;
    cam_cfg.saturation = state->camera_saturation;
    cam_cfg.sharpness = state->camera_sharpness;
    cam_cfg.denoise = state->camera_denoise;
    cam_cfg.color_filter = state->camera_color_filter;
    cam_cfg.vignette = state->camera_vignette;
    cam_cfg.glow = state->camera_glow;
    snprintf(cam_cfg.web_url, sizeof(cam_cfg.web_url), "%s", state->camera_web_url);
    camera_engine_update_settings(&cam_cfg);

    poll_keybind_capture();
    if (g_listeningKeybind < 0) {
        if (g_hotkey_stream_triggered) {
            g_hotkey_stream_triggered = false;
            if (!is_recording) {
                state->stream_enabled = true;
                state->action_start_requested = true;
            } else {
                state->action_stop_requested = true;
            }
        }
        if (g_hotkey_shot_region_triggered) {
            g_hotkey_shot_region_triggered = false;
            if (screenshot_capture_region_interactive(g_hWnd)) {
                char spath[512] = { 0 };
                if (screenshot_save_png(state->output_dir, spath, sizeof(spath))) {
                    show_saved_recording_toast(spath, state->output_dir, 0.0, lang);
                }
            }
        }
        if (g_hotkey_shot_full_triggered) {
            g_hotkey_shot_full_triggered = false;
            if (screenshot_capture_fullscreen()) {
                char spath[512] = { 0 };
                if (screenshot_save_png(state->output_dir, spath, sizeof(spath))) {
                    show_saved_recording_toast(spath, state->output_dir, 0.0, lang);
                }
            }
        }
    }

    int max_hz = get_monitor_refresh_rate();
    if (max_hz < 10) max_hz = 60;
    if (state->target_fps < 10) {
        state->target_fps = 10;
        state->action_settings_changed = true;
    } else if (state->target_fps > max_hz) {
        state->target_fps = max_hz;
        state->action_settings_changed = true;
    }

    apply_hotkey_preset(state->hotkey_start_stop_preset);

    if (g_hOverlayWnd) {
        if (is_recording && state->show_overlay_indicator) {
            int total_s = (int)state->duration_sec;
            int disp_fps = (int)(state->current_fps > 0.0f ? state->current_fps : (float)state->target_fps);
            static int s_lastOverlaySec = -1;
            static int s_lastOverlayFps = -1;
            if (total_s != s_lastOverlaySec || disp_fps != s_lastOverlayFps) {
                s_lastOverlaySec = total_s;
                s_lastOverlayFps = disp_fps;
                g_overlayHours = total_s / 3600;
                g_overlayMins = (total_s % 3600) / 60;
                g_overlaySecs = total_s % 60;
                g_overlayFps = disp_fps;
                InvalidateRect(g_hOverlayWnd, NULL, FALSE);
            }
            if (!IsWindowVisible(g_hOverlayWnd)) {
                SetWindowDisplayAffinity(g_hOverlayWnd, WDA_EXCLUDEFROMCAPTURE);
                ShowWindow(g_hOverlayWnd, SW_SHOWNOACTIVATE);
            }
        } else {
            if (IsWindowVisible(g_hOverlayWnd)) {
                ShowWindow(g_hOverlayWnd, SW_HIDE);
            }
        }
    }

    if (g_skipCurrentFrameRender) {
        g_previewEnabled = false;
        return;
    }

    bool preview_tab_active = false;
    int win_w = 960, win_h = 700;
    imgui_window_get_size(&win_w, &win_h);

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2((float)win_w, (float)win_h));

    if (!g_updateAutoChecked) {
        g_updateAutoChecked = true;
        start_update_check();
    }

    if (!g_uiLogsInitialized) {
        g_uiLogsInitialized = true;
        add_ui_log(tr(lang,
            "LifeScreen v" LIFESCREEN_VERSION " initialized. Zero-Copy GPU Pipeline ready.",
            "LifeScreen v" LIFESCREEN_VERSION " запущено. Zero-Copy GPU рушій готовий.",
            "LifeScreen v" LIFESCREEN_VERSION " 已就绪，零拷贝 GPU 管线已启动。",
            "LifeScreen v" LIFESCREEN_VERSION " initialisiert. Zero-Copy GPU Pipeline bereit.",
            "LifeScreen v" LIFESCREEN_VERSION " initialisé. Pipeline GPU Zero-Copy prêt.",
            "LifeScreen v" LIFESCREEN_VERSION " uruchomiony. Silnik Zero-Copy GPU gotowy."),
            ImVec4(0.24f, 0.84f, 0.48f, 1.0f));
    }

    if (g_lastUiState != state->state) {
        if (state->state == 2 && g_lastUiState != 3) {
            add_ui_log(blood_tr_ptr(88, lang),
                ImVec4(1.0f, 0.35f, 0.35f, 1.0f));
        } else if (state->state == 3) {
            add_ui_log(blood_tr_ptr(89, lang),
                ImVec4(1.0f, 0.7f, 0.2f, 1.0f));
        } else if (state->state == 2 && g_lastUiState == 3) {
            add_ui_log(blood_tr_ptr(90, lang),
                ImVec4(0.3f, 0.85f, 0.45f, 1.0f));
        } else if (state->state == 0 && (g_lastUiState == 2 || g_lastUiState == 3)) {
            double saved_mb = (double)state->file_bytes / (1024.0 * 1024.0);
            char stop_msg[256];
            snprintf(stop_msg, sizeof(stop_msg),
                blood_tr_ptr(91, lang),
                saved_mb);
            add_ui_log(stop_msg, ImVec4(0.3f, 0.85f, 0.45f, 1.0f));
            show_saved_recording_toast(state->last_recorded_path, state->output_dir, saved_mb, lang);
        }
        g_lastUiState = state->state;
    }

    ImGuiWindowFlags window_flags =
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoBringToFrontOnFocus;

    ImGui::Begin("LifeScreenMainWindow", NULL, window_flags);

    {
        ImVec2 hdr_start = ImGui::GetCursorScreenPos();
        ImDrawList* hbg = ImGui::GetWindowDrawList();
        ImVec2 h_p0 = ImVec2(hdr_start.x - 6.0f, hdr_start.y - 6.0f);
        ImVec2 h_p1 = ImVec2((float)win_w - 8.0f, hdr_start.y + 28.0f);
        ImU32 h_fill = ImGui::ColorConvertFloat4ToU32(theme_card_bg());
        ImU32 h_edge = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_Border));
        hbg->AddRectFilled(h_p0, h_p1, h_fill, 9.0f);
        hbg->AddRect(h_p0, h_p1, h_edge, 9.0f, 0, 1.0f);
        ImGui::TextColored(g_uiTheme == 2 ? ImVec4(0.11f, 0.36f, 0.88f, 1.00f) : ImVec4(0.22f, 0.74f, 0.98f, 1.00f), "%s", ic("\xEE\x9F\x88", "LifeScreen"));
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.20f, 0.82f, 0.50f, 1.00f), "v" LIFESCREEN_VERSION);
        ImGui::SameLine();
        LONG u_st = InterlockedCompareExchange(&g_updateState, 0, 0);
        LONG u_pct = InterlockedCompareExchange(&g_updateProgressPct, 0, 0);
        if (u_st == 3) {
            char up_lbl[64];
            snprintf(up_lbl, sizeof(up_lbl), "%s v%s", blood_tr_ptr(92, lang), g_latestVersion);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.62f, 0.36f, 1.00f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.16f, 0.74f, 0.44f, 1.00f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
            if (ImGui::SmallButton(ic("\xEE\xA2\x96", up_lbl))) {
                start_update_download();
            }
            ImGui::PopStyleColor(3);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s: v%s", blood_tr_ptr(93, lang), g_latestVersion);
            }
        } else if (u_st == 4) {
            char dl_lbl[48];
            snprintf(dl_lbl, sizeof(dl_lbl), "%s %ld%%", blood_tr_ptr(94, lang), (long)u_pct);
            ImGui::SmallButton(dl_lbl);
        } else if (u_st == 2 && g_latestVersion[0] != '\0') {
            char ok_lbl[48];
            snprintf(ok_lbl, sizeof(ok_lbl), "v%s", g_latestVersion);
            if (ImGui::SmallButton(ic("\xEE\x9C\xAC", ok_lbl))) {
                start_update_check();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s (v%s)", blood_tr_ptr(95, lang), g_latestVersion);
            }
        } else if (u_st == 1) {
            ImGui::TextDisabled("...");
        } else {
            if (ImGui::SmallButton(ic("\xEE\x9C\xAC", blood_tr_ptr(96, lang)))) {
                start_update_check();
            }
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", blood_tr_ptr(97, lang));

        const char* status_badge_text = is_recording
            ? (state->state == 3
                ? blood_tr_ptr(98, lang)
                : blood_tr_ptr(99, lang))
            : blood_tr_ptr(100, lang);
        ImVec4 status_badge_col = is_recording
            ? (state->state == 3 ? ImVec4(0.96f, 0.70f, 0.15f, 1.0f) : ImVec4(0.96f, 0.25f, 0.30f, 1.0f))
            : ImVec4(0.16f, 0.78f, 0.44f, 1.0f);

        const char* theme_names[3] = {
            blood_tr_ptr(101, lang),
            blood_tr_ptr(102, lang),
            blood_tr_ptr(103, lang)
        };
        const char* theme_btn_lbl = ic("\xEE\x9E\x90", theme_names[g_uiTheme]);
        ImVec2 theme_sz = ImGui::CalcTextSize(theme_btn_lbl);
        float theme_btn_w = theme_sz.x + 20.0f;

        ImVec2 badge_size = ImGui::CalcTextSize(status_badge_text);
        float pill_w = badge_size.x + 34.0f;
        float pill_h = 24.0f;
        float right_x = (float)win_w - pill_w - theme_btn_w - 28.0f;
        ImGui::SameLine(right_x);
        if (ImGui::SmallButton(theme_btn_lbl)) {
            apply_studio_theme((g_uiTheme + 1) % 3);
        }
        ImGui::SameLine();

        ImVec2 pill_p0 = ImVec2((float)win_w - pill_w - 14.0f, hdr_start.y - 2.0f);
        ImVec2 pill_p1 = ImVec2(pill_p0.x + pill_w, pill_p0.y + pill_h);
        ImDrawList* hdl = ImGui::GetWindowDrawList();
        ImU32 pill_bg = ImGui::ColorConvertFloat4ToU32(ImVec4(status_badge_col.x, status_badge_col.y, status_badge_col.z, 0.16f));
        ImU32 pill_bd = ImGui::ColorConvertFloat4ToU32(ImVec4(status_badge_col.x, status_badge_col.y, status_badge_col.z, 0.65f));
        hdl->AddRectFilled(pill_p0, pill_p1, pill_bg, pill_h * 0.5f);
        hdl->AddRect(pill_p0, pill_p1, pill_bd, pill_h * 0.5f, 0, 1.2f);
        float pulse = (is_recording && state->state == 2) ? (0.55f + 0.45f * sinf((float)ImGui::GetTime() * 5.0f)) : 1.0f;
        ImVec2 dot_c = ImVec2(pill_p0.x + 12.0f, (pill_p0.y + pill_p1.y) * 0.5f);
        if (is_recording && state->state == 2) {
            hdl->AddCircleFilled(dot_c, 6.5f, ImGui::ColorConvertFloat4ToU32(ImVec4(status_badge_col.x, status_badge_col.y, status_badge_col.z, 0.25f * pulse)));
        }
        hdl->AddCircleFilled(dot_c, 4.0f, ImGui::ColorConvertFloat4ToU32(ImVec4(status_badge_col.x, status_badge_col.y, status_badge_col.z, pulse)));
        hdl->AddText(ImVec2(pill_p0.x + 22.0f, pill_p0.y + (pill_h - badge_size.y) * 0.5f), ImGui::ColorConvertFloat4ToU32(status_badge_col), status_badge_text);
    }

    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::BeginTabBar("MainTabBar")) {
        if (ImGui::BeginTabItem(ic("\xEE\x9F\x88", blood_tr_ptr(104, lang)))) {
            ImGui::Spacing();

            float total_w = ImGui::GetContentRegionAvail().x;
            float avail_h = ImGui::GetContentRegionAvail().y;

            float spacing_y = ImGui::GetStyle().ItemSpacing.y;
            float spacing_x = ImGui::GetStyle().ItemSpacing.x;
            float total_gaps = spacing_y * 2.0f + 6.0f;
            float usable_h = (avail_h > total_gaps + 480.0f) ? (avail_h - total_gaps) : 500.0f;

            float h_row1 = usable_h * 0.48f;
            if (h_row1 < 252.0f) h_row1 = 252.0f;

            float h_row2 = usable_h * 0.23f;
            if (h_row2 < 122.0f) h_row2 = 122.0f;

            float h_row3 = usable_h - h_row1 - h_row2;
            if (h_row3 < 142.0f) h_row3 = 142.0f;

            float col_w = (total_w - spacing_x) * 0.5f;

            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
            ImGui::BeginChild("SourceCard", ImVec2(col_w, h_row1), true);
            {
                float s_inner_w = ImGui::GetContentRegionAvail().x;
                ImGui::TextColored(ImVec4(0.24f, 0.66f, 1.00f, 1.00f), "%s",
                    blood_tr_ptr(105, lang));
                float hdr_cam_btn_w = 114.0f;
                ImGui::SameLine(s_inner_w - hdr_cam_btn_w + 14.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 3.0f));
                if (state->camera_enabled) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.58f, 0.34f, 1.00f));
                else ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.34f, 0.58f, 1.00f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.99f, 1.00f, 1.00f));
                if (ImGui::Button(ic("\xEE\x9C\xA2", blood_tr_ptr(106, lang)), ImVec2(hdr_cam_btn_w, 26))) {
                    g_showCameraOverlayPopup = true;
                }
                ImGui::PopStyleColor(2);
                ImGui::PopStyleVar();
                ImGui::Spacing();

                bool is_screen = (state->capture_type == 0);
                bool is_window = (state->capture_type == 1);
                bool is_game   = (state->capture_type == 2);

                float btn_w = (s_inner_w - spacing_x * 2.0f) / 3.0f;
                float btn_h = (h_row1 > 270.0f) ? 36.0f : 32.0f;
                if (is_screen) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.50f, 0.92f, 1.00f)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1,1,1,1)); }
                if (ImGui::Button(ic("\xEE\x9F\xB4", blood_tr_ptr(107, lang)), ImVec2(btn_w, btn_h))) state->capture_type = 0;
                if (is_screen) ImGui::PopStyleColor(2);

                ImGui::SameLine();
                if (is_window) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.50f, 0.92f, 1.00f)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1,1,1,1)); }
                if (ImGui::Button(ic("\xEE\x9C\xB7", blood_tr_ptr(108, lang)), ImVec2(btn_w, btn_h))) state->capture_type = 1;
                if (is_window) ImGui::PopStyleColor(2);

                ImGui::SameLine();
                if (is_game) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.50f, 0.92f, 1.00f)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1,1,1,1)); }
                if (ImGui::Button(ic("\xEE\x9F\xBC", blood_tr_ptr(109, lang)), ImVec2(btn_w, btn_h))) state->capture_type = 2;
                if (is_game) ImGui::PopStyleColor(2);

                ImGui::Spacing();

                float refresh_w = 84.0f;
                if (state->capture_type == 0) {
                    ImGui::TextDisabled("%s", blood_tr_ptr(110, lang));
                    const char* current_mon = (state->monitor_count > 0 && state->selected_monitor < state->monitor_count)
                        ? state->monitor_names[state->selected_monitor]
                        : blood_tr_ptr(111, lang);
                    ImGui::SetNextItemWidth(s_inner_w);
                    if (ImGui::BeginCombo("##MonitorSelect", current_mon)) {
                        for (int i = 0; i < state->monitor_count; i++) {
                            bool is_selected = (state->selected_monitor == i);
                            if (ImGui::Selectable(state->monitor_names[i], is_selected)) {
                                state->selected_monitor = i;
                            }
                        }
                        ImGui::EndCombo();
                    }
                } else if (state->capture_type == 1) {
                    ImGui::TextDisabled("%s", blood_tr_ptr(112, lang));
                    const char* current_win = (state->window_count > 0 && state->selected_window < state->window_count)
                        ? state->window_names[state->selected_window]
                        : blood_tr_ptr(113, lang);
                    ImGui::SetNextItemWidth(s_inner_w - refresh_w - spacing_x);
                    if (ImGui::BeginCombo("##WindowSelect", current_win)) {
                        for (int i = 0; i < state->window_count; i++) {
                            bool is_selected = (state->selected_window == i);
                            if (ImGui::Selectable(state->window_names[i], is_selected)) {
                                state->selected_window = i;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button(blood_tr_ptr(114, lang), ImVec2(refresh_w, 26))) {
                        state->action_refresh_windows_requested = true;
                    }
                } else {
                    ImGui::TextDisabled("%s", blood_tr_ptr(115, lang));
                    const char* current_win = (state->window_count > 0 && state->selected_window < state->window_count)
                        ? state->window_names[state->selected_window]
                        : blood_tr_ptr(116, lang);
                    ImGui::SetNextItemWidth(s_inner_w - refresh_w - spacing_x);
                    if (ImGui::BeginCombo("##GameSelect", current_win)) {
                        for (int i = 0; i < state->window_count; i++) {
                            bool is_selected = (state->selected_window == i);
                            if (ImGui::Selectable(state->window_names[i], is_selected)) {
                                state->selected_window = i;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button(blood_tr_ptr(117, lang), ImVec2(refresh_w, 26))) {
                        state->action_refresh_windows_requested = true;
                    }
                }

                ImGui::Spacing();
                float half_col_x = ImGui::GetCursorPosX() + s_inner_w * 0.50f;
                if (ImGui::Checkbox(blood_tr_ptr(118, lang), &state->capture_cursor)) {
                    state->action_settings_changed = true;
                }
                ImGui::SameLine(half_col_x);
                char hk_ov[64], ov_lbl[96];
                format_keybind(&g_keybinds[0], hk_ov, sizeof(hk_ov));
                snprintf(ov_lbl, sizeof(ov_lbl), "%s (%s)##OvChk",
                    blood_tr_ptr(119, lang), hk_ov);
                if (ImGui::Checkbox(ov_lbl, &state->show_overlay_indicator)) {
                    state->action_settings_changed = true;
                }

                if (ImGui::Checkbox(blood_tr_ptr(120, lang), &state->low_end_mode)) {
                    state->action_settings_changed = true;
                    if (state->low_end_mode) {
                        state->output_resolution = 1;
                        state->target_fps = 30;
                        state->encoder_preset = 0;
                        if ((state->encoder_caps_mask & (1 << 6)) != 0) {
                            state->encoder_choice = 0;
                            state->qsv_low_power = true;
                            state->qsv_async_depth = 4;
                        } else if ((state->encoder_caps_mask & (1 << 11)) != 0) {
                            state->encoder_choice = 4;
                            state->wmf_hw_encoding = true;
                        } else if ((state->encoder_caps_mask & ((1 << 0) | (1 << 3))) != 0) {
                            state->encoder_choice = 3;
                        }
                    }
                }
                ImGui::SameLine(half_col_x);
                if (ImGui::Checkbox(blood_tr_ptr(121, lang), &state->separate_audio_tracks)) {
                    state->action_settings_changed = true;
                }

                ImGui::Spacing();
                const char* cap_engine = (state->capture_type == 2) ? "Game Hook + WGC" : "WGC Zero-Copy";
                const char* enc_names[8] = {
                    "QuickSync H.264", "QuickSync HEVC", "Intel MSDK",
                    "NVENC / AMF HW", "WMF Hardware", "OpenH264",
                    "libx264 CPU", "MJPEG"
                };
                const char* active_enc = (state->encoder_choice >= 0 && state->encoder_choice < 8)
                    ? enc_names[state->encoder_choice] : "Auto";
                char engine_pill[96];
                snprintf(engine_pill, sizeof(engine_pill), "%s  |  %s", cap_engine, active_enc);
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
                ImGui::BeginChild("##EnginePill", ImVec2(s_inner_w, 26.0f), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
                ImVec2 esz = ImGui::CalcTextSize(engine_pill);
                ImGui::SetCursorPosY((26.0f - esz.y) * 0.5f);
                ImGui::SetCursorPosX((s_inner_w - esz.x) * 0.5f);
                ImGui::TextColored(ImVec4(0.45f, 0.78f, 0.96f, 1.00f), "%s", engine_pill);
                ImGui::EndChild();
                ImGui::PopStyleColor();
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();

            ImGui::SameLine();

            if (is_recording && g_micTestActive) {
                g_micTestActive = false;
            }
            update_mic_test_state(g_micTestActive && !is_recording, state);

            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
            ImGui::BeginChild("AudioCard", ImVec2(col_w, h_row1), true);
            {
                float inner_w = ImGui::GetContentRegionAvail().x;
                float hdr_btn1_w = 112.0f;
                float hdr_btn2_w = 96.0f;

                ImGui::TextColored(ImVec4(0.24f, 0.66f, 1.00f, 1.00f), "%s",
                    blood_tr_ptr(122, lang));
                ImGui::SameLine(inner_w - hdr_btn1_w - hdr_btn2_w - spacing_x + 14.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 3.0f));
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.34f, 0.58f, 1.00f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.99f, 1.00f, 1.00f));
                if (ImGui::Button(ic("\xEE\xA7\xA9", blood_tr_ptr(123, lang)), ImVec2(hdr_btn1_w, 26))) {
                    g_showAudioFiltersPopup = true;
                }
                ImGui::PopStyleColor(2);
                ImGui::SameLine();
                if (ImGui::Button(ic("\xEE\x9D\xA7", blood_tr_ptr(124, lang)), ImVec2(hdr_btn2_w, 26))) {
                    g_showAppMixerPopup = true;
                }
                ImGui::PopStyleVar();

                ImGui::Spacing();

                float test_btn_w = 68.0f;
                float meter_w = 118.0f;

                if (ImGui::Checkbox(blood_tr_ptr(125, lang), &state->record_system_audio)) {
                    state->action_settings_changed = true;
                }
                ImGui::SameLine();
                float avail1 = ImGui::GetContentRegionAvail().x - test_btn_w - spacing_x;
                if (avail1 < 90.0f) avail1 = 90.0f;
                ImGui::SetNextItemWidth(avail1);
                const char* cur_out = (state->audio_output_count > 0 && state->selected_audio_output < state->audio_output_count)
                    ? state->audio_output_names[state->selected_audio_output]
                    : blood_tr_ptr(126, lang);
                if (ImGui::BeginCombo("##AudioOutDev", cur_out)) {
                    for (int i = 0; i < state->audio_output_count; i++) {
                        bool is_sel = (state->selected_audio_output == i);
                        if (ImGui::Selectable(state->audio_output_names[i], is_sel)) {
                            state->selected_audio_output = i;
                            state->action_settings_changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                if (ImGui::Button(blood_tr_ptr(127, lang), ImVec2(test_btn_w, 24))) {
                    trigger_speaker_test(state->selected_audio_output, state->system_volume);
                }

                ImGui::BeginDisabled(!state->record_system_audio);
                float slider_w = inner_w - meter_w - spacing_x;
                if (slider_w < 100.0f) slider_w = 100.0f;
                ImGui::SetNextItemWidth(slider_w);
                int sys_pct = (int)(state->system_volume * 100.0f + 0.5f);
                char sys_vol_label[48];
                snprintf(sys_vol_label, sizeof(sys_vol_label), "%s: %%d%%%%",
                    blood_tr_ptr(128, lang));
                if (ImGui::SliderInt("##SysVol", &sys_pct, 0, 150, sys_vol_label)) {
                    state->system_volume = (float)sys_pct / 100.0f;
                    state->action_settings_changed = true;
                }
                ImGui::SameLine();
                draw_led_vu_meter("##SysMeter", state->sys_audio_level, state->record_system_audio, meter_w, 22.0f);
                ImGui::EndDisabled();

                ImGui::Spacing();

                if (ImGui::Checkbox(blood_tr_ptr(129, lang), &state->record_microphone)) {
                    state->action_settings_changed = true;
                }
                ImGui::SameLine();
                float avail2 = ImGui::GetContentRegionAvail().x - test_btn_w - spacing_x;
                if (avail2 < 90.0f) avail2 = 90.0f;
                ImGui::SetNextItemWidth(avail2);
                const char* cur_in = (state->audio_input_count > 0 && state->selected_audio_input < state->audio_input_count)
                    ? state->audio_input_names[state->selected_audio_input]
                    : blood_tr_ptr(130, lang);
                if (ImGui::BeginCombo("##AudioInDev", cur_in)) {
                    for (int i = 0; i < state->audio_input_count; i++) {
                        bool is_sel = (state->selected_audio_input == i);
                        if (ImGui::Selectable(state->audio_input_names[i], is_sel)) {
                            state->selected_audio_input = i;
                            state->action_settings_changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                ImGui::BeginDisabled(is_recording);
                if (g_micTestActive) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.58f, 0.34f, 1.00f));
                if (ImGui::Button(
                        g_micTestActive
                            ? blood_tr_ptr(131, lang)
                            : blood_tr_ptr(132, lang),
                        ImVec2(test_btn_w, 24))) {
                    g_micTestActive = !g_micTestActive;
                }
                if (g_micTestActive) ImGui::PopStyleColor();
                ImGui::EndDisabled();

                ImGui::BeginDisabled(!state->record_microphone && !g_micTestActive);
                ImGui::SetNextItemWidth(slider_w);
                int mic_pct = (int)(state->mic_volume * 100.0f + 0.5f);
                char mic_vol_label[48];
                snprintf(mic_vol_label, sizeof(mic_vol_label), "%s: %%d%%%%",
                    blood_tr_ptr(133, lang));
                if (ImGui::SliderInt("##MicVol", &mic_pct, 0, 200, mic_vol_label)) {
                    state->mic_volume = (float)mic_pct / 100.0f;
                    state->action_settings_changed = true;
                }
                ImGui::SameLine();
                float shown_mic = g_micTestActive ? g_micTestLevel : state->mic_audio_level;
                draw_led_vu_meter("##MicMeter", shown_mic, state->record_microphone || g_micTestActive, meter_w, 22.0f);
                ImGui::EndDisabled();

                ImGui::Spacing();
                if (ImGui::Checkbox(blood_tr_ptr(134, lang), &state->mic_noise_suppression)) {
                    state->action_settings_changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Checkbox(blood_tr_ptr(135, lang), &state->mic_compressor)) {
                    state->action_settings_changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Checkbox(blood_tr_ptr(136, lang), &state->sys_compressor)) {
                    state->action_settings_changed = true;
                }
                if (ImGui::Checkbox(blood_tr_ptr(137, lang),
                    &state->save_separate_audio_file)) {
                    state->action_settings_changed = true;
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();

            const char* filters_modal_title = blood_tr_ptr(138, lang);
            if (g_showAudioFiltersPopup) {
                ImGui::OpenPopup(filters_modal_title);
                g_showAudioFiltersPopup = false;
            }
            bool filters_modal_open = true;
            if (ImGui::BeginPopupModal(filters_modal_title, &filters_modal_open, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::PushItemWidth(260.0f);

                ImGui::BeginDisabled(is_recording);
                if (g_micTestActive) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.58f, 0.34f, 1.00f));
                if (ImGui::Button(
                        g_micTestActive
                            ? blood_tr_ptr(139, lang)
                            : blood_tr_ptr(140, lang),
                        ImVec2(240.0f, 26.0f))) {
                    g_micTestActive = !g_micTestActive;
                }
                if (g_micTestActive) ImGui::PopStyleColor();
                ImGui::EndDisabled();
                ImGui::SameLine();
                float modal_mic = g_micTestActive ? g_micTestLevel : state->mic_audio_level;
                draw_led_vu_meter("##ModalMicMeter", modal_mic, state->record_microphone || g_micTestActive, 150.0f, 26.0f);

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::TextColored(ImVec4(0.24f, 0.66f, 1.00f, 1.00f), "%s",
                    blood_tr_ptr(141, lang));
                if (ImGui::Checkbox(blood_tr_ptr(142, lang), &state->mic_noise_suppression)) {
                    state->action_settings_changed = true;
                }
                if (state->mic_noise_suppression) {
                    const char* ns_modes[2] = {
                        blood_tr_ptr(143, lang),
                        blood_tr_ptr(144, lang)
                    };
                    if (ImGui::Combo(blood_tr_ptr(145, lang), &state->mic_ns_mode, ns_modes, 2)) {
                        state->action_settings_changed = true;
                    }
                    int ns_pct = (int)(state->mic_ns_strength * 100.0f + 0.5f);
                    if (ImGui::SliderInt(blood_tr_ptr(146, lang), &ns_pct, 5, 100, "%d%%")) {
                        state->mic_ns_strength = (float)ns_pct / 100.0f;
                        state->action_settings_changed = true;
                    }
                }
                if (ImGui::Checkbox(blood_tr_ptr(147, lang), &state->mic_compressor)) {
                    state->action_settings_changed = true;
                }
                if (state->mic_compressor) {
                    int comp_pct = (int)(state->mic_comp_amount * 100.0f + 0.5f);
                    if (ImGui::SliderInt(blood_tr_ptr(148, lang), &comp_pct, 0, 100, "%d%%")) {
                        state->mic_comp_amount = (float)comp_pct / 100.0f;
                        state->action_settings_changed = true;
                    }
                }
                int mic_gdb = (int)(state->mic_gain_db + (state->mic_gain_db >= 0 ? 0.5f : -0.5f));
                if (ImGui::SliderInt(blood_tr_ptr(149, lang), &mic_gdb, -12, 24, "%d dB")) {
                    state->mic_gain_db = (float)mic_gdb;
                    state->action_settings_changed = true;
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::TextColored(ImVec4(0.24f, 0.66f, 1.00f, 1.00f), "%s",
                    blood_tr_ptr(150, lang));
                ImGui::PushID("PopSysAudio");
                render_process_audio_controls(state, lang);
                ImGui::PopID();
                ImGui::SameLine();
                if (ImGui::SmallButton(blood_tr_ptr(151, lang))) {
                    trigger_speaker_test(state->selected_audio_output, state->system_volume);
                }
                if (ImGui::Checkbox(blood_tr_ptr(152, lang), &state->sys_clarity_filter)) {
                    state->action_settings_changed = true;
                }
                if (ImGui::Checkbox(blood_tr_ptr(153, lang), &state->sys_compressor)) {
                    state->action_settings_changed = true;
                }
                if (state->sys_compressor) {
                    int scomp_pct = (int)(state->sys_comp_amount * 100.0f + 0.5f);
                    if (ImGui::SliderInt(blood_tr_ptr(154, lang), &scomp_pct, 0, 100, "%d%%")) {
                        state->sys_comp_amount = (float)scomp_pct / 100.0f;
                        state->action_settings_changed = true;
                    }
                }
                int sys_gdb = (int)(state->sys_gain_db + (state->sys_gain_db >= 0 ? 0.5f : -0.5f));
                if (ImGui::SliderInt(blood_tr_ptr(155, lang), &sys_gdb, -12, 18, "%d dB")) {
                    state->sys_gain_db = (float)sys_gdb;
                    state->action_settings_changed = true;
                }

                ImGui::PopItemWidth();
                ImGui::Spacing();
                if (ImGui::Button(blood_tr_ptr(156, lang), ImVec2(140, 28))) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }

            const char* mixer_modal_title = blood_tr_ptr(157, lang);
            if (g_showAppMixerPopup) {
                ImGui::OpenPopup(mixer_modal_title);
                g_showAppMixerPopup = false;
            }
            bool mixer_modal_open = true;
            if (ImGui::BeginPopupModal(mixer_modal_title, &mixer_modal_open, ImGuiWindowFlags_AlwaysAutoResize)) {
                render_app_audio_mixer_ui(lang);
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                if (ImGui::Button(blood_tr_ptr(158, lang), ImVec2(140, 28))) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }

            const char* cam_modal_title = blood_tr_ptr(159, lang);
            if (g_showCameraOverlayPopup) {
                ImGui::OpenPopup(cam_modal_title);
                g_showCameraOverlayPopup = false;
            }
            bool cam_modal_open = true;
            if (ImGui::BeginPopupModal(cam_modal_title, &cam_modal_open, ImGuiWindowFlags_AlwaysAutoResize)) {
                render_camera_controls(state, lang);
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                if (ImGui::Button(blood_tr_ptr(160, lang), ImVec2(140, 28))) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }

            ImGui::Spacing();

            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
            ImGui::BeginChild("QuickSettingsCard", ImVec2(total_w, h_row2), true);
            {
                ImGui::TextColored(ImVec4(0.24f, 0.66f, 1.00f, 1.00f), "%s",
                    blood_tr_ptr(161, lang));
                ImGui::Spacing();

                float card_w = ImGui::GetContentRegionAvail().x;
                float col3_w = (card_w - (spacing_x * 2.0f)) / 3.0f;
                float start_x = ImGui::GetCursorPosX();

                ImGui::TextDisabled("%s", blood_tr_ptr(162, lang));
                ImGui::SameLine();
                const char* quick_formats[] = { "MKV", "MP4", "MOV", "WebM", "WMV", "FLV", "F4V", "AVCHD" };
                float fmt_w = (start_x + col3_w) - ImGui::GetCursorPosX() - 4.0f;
                if (fmt_w < 90.0f) fmt_w = 90.0f;
                ImGui::SetNextItemWidth(fmt_w);
                if (ImGui::Combo("##QuickFormat", &state->container_format, quick_formats, 8)) {
                    state->action_settings_changed = true;
                }

                ImGui::SameLine(start_x + col3_w + spacing_x);
                ImGui::TextDisabled("%s", blood_tr_ptr(163, lang));
                ImGui::SameLine();
                const char* quick_res[] = {
                    blood_tr_ptr(164, lang),
                    "1080p (Full HD)",
                    "720p (HD)",
                    "480p (SD)"
                };
                float res_w = (start_x + col3_w * 2.0f + spacing_x) - ImGui::GetCursorPosX() - 4.0f;
                if (res_w < 90.0f) res_w = 90.0f;
                ImGui::SetNextItemWidth(res_w);
                if (ImGui::Combo("##QuickRes", &state->output_resolution, quick_res, 4)) {
                    state->action_settings_changed = true;
                }

                ImGui::SameLine(start_x + (col3_w + spacing_x) * 2.0f);
                ImGui::TextDisabled("FPS:");
                ImGui::SameLine();
                float eco_w = 78.0f;
                float fps_w = (start_x + card_w) - ImGui::GetCursorPosX() - eco_w - spacing_x;
                if (fps_w < 75.0f) fps_w = 75.0f;
                ImGui::SetNextItemWidth(fps_w);
                if (ImGui::SliderInt("##QuickFps", &state->target_fps, 10, max_hz, "%d FPS")) {
                    if (state->target_fps < 10) state->target_fps = 10;
                    if (state->target_fps > max_hz) state->target_fps = max_hz;
                    state->action_settings_changed = true;
                }
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.52f, 0.32f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.16f, 0.64f, 0.40f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                if (ImGui::Button(ic("\xEE\xA5\x85", blood_tr_ptr(165, lang)), ImVec2(eco_w, 26))) {
                    state->target_fps = (30 <= max_hz) ? 30 : max_hz;
                    state->encoder_preset = 0;
                    state->rate_control = 2;
                    state->quality_cqp = 23;
                    state->action_settings_changed = true;
                }
                ImGui::PopStyleColor(3);

                ImGui::Spacing();

                ImGui::TextDisabled("%s", blood_tr_ptr(166, lang));
                ImGui::SameLine();

                float btn1_w = 112.0f;
                float btn2_w = 104.0f;
                float remaining_row_w = ImGui::GetContentRegionAvail().x;
                float input_w = remaining_row_w - btn1_w - btn2_w - (spacing_x * 2.0f);
                if (input_w < 100.0f) input_w = 100.0f;

                ImGui::SetNextItemWidth(input_w);
                ImGui::InputText("##QuickOutputDir", state->output_dir, sizeof(state->output_dir));
                ImGui::SameLine();
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 3.0f));
                if (ImGui::Button(ic("\xEE\xA2\xB7", blood_tr_ptr(167, lang)), ImVec2(btn1_w, 26))) {
                    if (pick_folder_dialog(state->output_dir, sizeof(state->output_dir), g_hWnd)) {
                        state->action_settings_changed = true;
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button(ic("\xEE\xA2\xB7", blood_tr_ptr(168, lang)), ImVec2(btn2_w, 26))) {
                    state->action_open_folder_requested = true;
                }
                ImGui::PopStyleVar();
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();

            ImGui::Spacing();

            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
            ImGui::BeginChild("ActionCard", ImVec2(total_w, h_row3), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            {
                float a_inner_w = ImGui::GetContentRegionAvail().x;
                float btn_h = (h_row3 > 200.0f) ? 48.0f : 42.0f;
                char hk_rec_lbl[64];
                format_keybind(&g_keybinds[0], hk_rec_lbl, sizeof(hk_rec_lbl));
                if (!is_recording) {
                    float rec_btn_w = (a_inner_w < 440.0f) ? (a_inner_w - 20.0f) : 420.0f;
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (a_inner_w - rec_btn_w) * 0.5f);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.16f, 0.25f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.24f, 0.33f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.72f, 0.12f, 0.20f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
                    char start_lbl[128];
                    snprintf(start_lbl, sizeof(start_lbl), "%s (%s)##RecStart",
                        blood_tr_ptr(169, lang), hk_rec_lbl);
                    if (ImGui::Button(ic("\xEE\x9F\x88", start_lbl), ImVec2(rec_btn_w, btn_h))) {
                        state->action_start_requested = true;
                    }
                    ImGui::PopStyleColor(4);
                } else {
                    float pair_w = 270.0f + spacing_x + 190.0f;
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (a_inner_w - pair_w) * 0.5f);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.82f, 0.20f, 0.26f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.92f, 0.28f, 0.34f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.68f, 0.14f, 0.20f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
                    char stop_lbl[128];
                    snprintf(stop_lbl, sizeof(stop_lbl), "%s (%s)##RecStop",
                        blood_tr_ptr(170, lang), hk_rec_lbl);
                    if (ImGui::Button(ic("\xEE\x9C\x9A", stop_lbl), ImVec2(270, btn_h))) {
                        state->action_stop_requested = true;
                    }
                    ImGui::PopStyleColor(4);

                    ImGui::SameLine();
                    bool is_paused = (state->state == 3);
                    ImGui::PushStyleColor(ImGuiCol_Button, is_paused ? ImVec4(0.14f, 0.62f, 0.36f, 1.0f) : ImVec4(0.22f, 0.32f, 0.48f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, is_paused ? ImVec4(0.18f, 0.72f, 0.42f, 1.0f) : ImVec4(0.28f, 0.40f, 0.58f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
                    if (ImGui::Button(
                        is_paused
                            ? ic("\xEE\x9D\xA8", blood_tr_ptr(171, lang))
                            : ic("\xEE\x9D\xA9", blood_tr_ptr(172, lang)),
                        ImVec2(190, btn_h))) {
                        state->action_pause_toggle_requested = true;
                    }
                    ImGui::PopStyleColor(3);
                }

                ImGui::Spacing();

                char time_buf[32];
                format_duration(state->duration_sec, time_buf, sizeof(time_buf));
                char timer_text[128];
                snprintf(timer_text, sizeof(timer_text), "%s   |   %s", time_buf,
                    is_recording
                        ? (state->state == 3
                            ? blood_tr_ptr(173, lang)
                            : blood_tr_ptr(174, lang))
                        : blood_tr_ptr(175, lang));
                ImVec2 t_sz = ImGui::CalcTextSize(timer_text);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (a_inner_w - t_sz.x) * 0.5f);
                ImGui::TextColored(is_recording ? ImVec4(0.96f, 0.26f, 0.30f, 1.0f) : theme_accent_color(), "%s", timer_text);

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                float tile_w = (a_inner_w - spacing_x * 3.0f) / 4.0f;
                float tile_h = (h_row3 > 200.0f) ? 40.0f : 34.0f;
                double mb = (double)state->file_bytes / (1024.0 * 1024.0);

                char v1[48], v2[48], v3[48], v4[48];
                snprintf(v1, sizeof(v1), "%.1f MB", mb);
                snprintf(v2, sizeof(v2), "%u kbps", state->bitrate_kbps);
                snprintf(v3, sizeof(v3), "%.1f / %d", state->current_fps, state->target_fps);
                snprintf(v4, sizeof(v4), "%llu", (unsigned long long)state->dropped_frames);

                draw_telemetry_badge("tel_size", blood_tr_ptr(176, lang), v1, ImVec4(0.28f, 0.72f, 1.00f, 1.0f), tile_w, tile_h);
                ImGui::SameLine();
                draw_telemetry_badge("tel_br", blood_tr_ptr(177, lang), v2, ImVec4(0.25f, 0.85f, 0.48f, 1.0f), tile_w, tile_h);
                ImGui::SameLine();
                draw_telemetry_badge("tel_fps", "FPS", v3, ImVec4(0.98f, 0.82f, 0.28f, 1.0f), tile_w, tile_h);
                ImGui::SameLine();
                draw_telemetry_badge("tel_drop", blood_tr_ptr(178, lang), v4, (state->dropped_frames > 0) ? ImVec4(0.98f, 0.32f, 0.32f, 1.0f) : ImVec4(0.55f, 0.65f, 0.78f, 1.0f), tile_w, tile_h);
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(ic("\xEE\x9E\x8B", blood_tr_ptr(179, lang)))) {
            preview_tab_active = true;
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
            ImGui::BeginChild("LivePreviewCard", ImVec2(0, 0), true, ImGuiWindowFlags_NoScrollbar);
            {
                ImGui::TextColored(ImVec4(0.25f, 0.75f, 1.0f, 1.0f), "%s",
                    blood_tr_ptr(180, lang));
                ImGui::SameLine();
                if (ImGui::SmallButton(g_previewPaused
                    ? ic("\xEE\x9D\xA8", blood_tr_ptr(181, lang))
                    : ic("\xEE\x9D\xA9", blood_tr_ptr(182, lang)))) {
                    g_previewPaused = !g_previewPaused;
                }
                ImGui::SameLine();
                if (ImGui::Checkbox(blood_tr_ptr(183, lang), &state->camera_enabled)) {
                    state->action_settings_changed = true;
                }
                ImGui::SameLine();
                if (g_showLiveCamPanel) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.44f, 0.78f, 1.00f));
                if (ImGui::SmallButton(ic("\xEE\x9C\xA2", blood_tr_ptr(184, lang)))) {
                    g_showLiveCamPanel = !g_showLiveCamPanel;
                }
                if (g_showLiveCamPanel) ImGui::PopStyleColor();
                ImGui::SameLine();
                if (ImGui::SmallButton(blood_tr_ptr(185, lang))) {
                    g_showCameraOverlayPopup = true;
                }

                ImGui::Separator();
                ImGui::Spacing();

                ImVec2 full_avail = ImGui::GetContentRegionAvail();
                float side_w = (g_showLiveCamPanel && full_avail.x > 640.0f) ? 298.0f : 0.0f;
                float stage_w = (side_w > 0.0f) ? (full_avail.x - side_w - 10.0f) : full_avail.x;
                float stage_h = full_avail.y;

                ImGui::BeginChild("LiveStageArea", ImVec2(stage_w, stage_h), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
                {
                    ImVec2 avail = ImGui::GetContentRegionAvail();
                    bool has_screen_srv = (g_pPreviewSRV && g_previewWidth > 0 && g_previewHeight > 0 && !g_previewPaused);
                    float ref_w = has_screen_srv ? (float)g_previewWidth : 1920.0f;
                    float ref_h = has_screen_srv ? (float)g_previewHeight : 1080.0f;
                    float aspect = ref_w / ref_h;
                    float draw_w = avail.x;
                    float draw_h = draw_w / aspect;
                    if (draw_h > avail.y) {
                        draw_h = avail.y;
                        draw_w = draw_h * aspect;
                    }
                    if (draw_w < 64.0f) draw_w = 64.0f;
                    if (draw_h < 36.0f) draw_h = 36.0f;

                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail.x - draw_w) * 0.5f);
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (avail.y - draw_h) * 0.5f);
                    ImVec2 img_min = ImGui::GetCursorScreenPos();
                    ImVec2 img_max = ImVec2(img_min.x + draw_w, img_min.y + draw_h);
                    ImDrawList* draw_list = ImGui::GetWindowDrawList();

                    if (has_screen_srv) {
                        ImGui::Image((ImTextureID)(intptr_t)g_pPreviewSRV, ImVec2(draw_w, draw_h));
                    } else {
                        ImGui::Dummy(ImVec2(draw_w, draw_h));
                        draw_list->AddRectFilled(img_min, img_max, IM_COL32(14, 18, 26, 255), 8.0f);
                        draw_list->AddRect(img_min, img_max, IM_COL32(45, 58, 78, 220), 8.0f, 0, 1.5f);
                        for (int gx = 1; gx < 3; gx++) {
                            float lx = img_min.x + draw_w * ((float)gx / 3.0f);
                            draw_list->AddLine(ImVec2(lx, img_min.y), ImVec2(lx, img_max.y), IM_COL32(255, 255, 255, 16), 1.0f);
                        }
                        for (int gy = 1; gy < 3; gy++) {
                            float ly = img_min.y + draw_h * ((float)gy / 3.0f);
                            draw_list->AddLine(ImVec2(img_min.x, ly), ImVec2(img_max.x, ly), IM_COL32(255, 255, 255, 16), 1.0f);
                        }
                        const char* msg = is_recording
                            ? blood_tr_ptr(186, lang)
                            : blood_tr_ptr(187, lang);
                        ImVec2 tsz = ImGui::CalcTextSize(msg);
                        draw_list->AddText(ImVec2(img_min.x + (draw_w - tsz.x) * 0.5f, img_min.y + 14.0f), IM_COL32(148, 163, 184, 220), msg);
                    }

                    if (state->camera_enabled) {
                        void* cam_srv = NULL;
                        int cam_w = 0, cam_h = 0;
                        camera_engine_update_d3d11_preview(g_pd3dDevice, g_pd3dDeviceContext, &cam_srv, &cam_w, &cam_h);
                        if (cam_srv && cam_w > 0 && cam_h > 0) {
                            float c_aspect = (state->camera_shape == 2) ? 1.0f : ((float)cam_w / (float)cam_h);
                            float c_w = draw_w * state->camera_size_pct;
                            if (c_w < 32.0f) c_w = 32.0f;
                            if (c_w > draw_w) c_w = draw_w;
                            float c_h = c_w / c_aspect;
                            if (c_h > draw_h) {
                                c_h = draw_h;
                                c_w = c_h * c_aspect;
                            }
                            float m_x = (float)state->camera_margin_px * (draw_w / ref_w);
                            float m_y = (float)state->camera_margin_px * (draw_h / ref_h);
                            if (m_x < 2.0f) m_x = 2.0f;
                            if (m_y < 2.0f) m_y = 2.0f;

                            float c_x = 0.0f, c_y = 0.0f;
                            switch (state->camera_position) {
                                case 0: c_x = img_min.x + draw_w - m_x - c_w; c_y = img_min.y + draw_h - m_y - c_h; break;
                                case 1: c_x = img_min.x + m_x; c_y = img_min.y + draw_h - m_y - c_h; break;
                                case 2: c_x = img_min.x + draw_w - m_x - c_w; c_y = img_min.y + m_y; break;
                                case 3: c_x = img_min.x + m_x; c_y = img_min.y + m_y; break;
                                case 4: c_x = img_min.x + (draw_w - c_w) * 0.5f; c_y = img_min.y + draw_h - m_y - c_h; break;
                                case 5: c_x = img_min.x + (draw_w - c_w) * 0.5f; c_y = img_min.y + m_y; break;
                                case 6: c_x = img_min.x + m_x; c_y = img_min.y + (draw_h - c_h) * 0.5f; break;
                                case 7: c_x = img_min.x + draw_w - m_x - c_w; c_y = img_min.y + (draw_h - c_h) * 0.5f; break;
                                case 8: default:
                                    c_x = img_min.x + state->camera_pos_x * (draw_w - c_w);
                                    c_y = img_min.y + state->camera_pos_y * (draw_h - c_h);
                                    break;
                            }

                            static bool s_draggingCam = false;
                            static bool s_resizingCam = false;
                            static ImVec2 s_dragOffset = ImVec2(0.0f, 0.0f);
                            static float s_resizeStartX = 0.0f;
                            static float s_resizeStartPct = 0.22f;

                            ImGuiIO& pio = ImGui::GetIO();
                            ImVec2 mp = pio.MousePos;
                            bool over_grip = (mp.x >= c_x + c_w - 18.0f && mp.x <= c_x + c_w + 6.0f &&
                                              mp.y >= c_y + c_h - 18.0f && mp.y <= c_y + c_h + 6.0f);
                            bool over_cam = (mp.x >= c_x && mp.x <= c_x + c_w && mp.y >= c_y && mp.y <= c_y + c_h);
                            bool snapped_x = false;
                            bool snapped_y = false;

                            if (!ImGui::IsPopupOpen(NULL, ImGuiPopupFlags_AnyPopupId)) {
                                if (over_cam && fabsf(pio.MouseWheel) > 0.01f) {
                                    float next_pct = state->camera_size_pct + pio.MouseWheel * 0.02f;
                                    if (next_pct < 0.08f) next_pct = 0.08f;
                                    if (next_pct > 0.65f) next_pct = 0.65f;
                                    state->camera_size_pct = next_pct;
                                    state->action_settings_changed = true;
                                }

                                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                                    if (over_grip) {
                                        s_resizingCam = true;
                                        s_resizeStartX = mp.x;
                                        s_resizeStartPct = state->camera_size_pct;
                                    } else if (over_cam) {
                                        s_draggingCam = true;
                                        s_dragOffset = ImVec2(mp.x - c_x, mp.y - c_y);
                                        if (state->camera_position != 8) {
                                            float span_x = (draw_w - c_w > 1.0f) ? (draw_w - c_w) : 1.0f;
                                            float span_y = (draw_h - c_h > 1.0f) ? (draw_h - c_h) : 1.0f;
                                            state->camera_pos_x = (c_x - img_min.x) / span_x;
                                            state->camera_pos_y = (c_y - img_min.y) / span_y;
                                            state->camera_position = 8;
                                        }
                                    }
                                }

                                if (s_resizingCam) {
                                    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                                        float delta_pct = (mp.x - s_resizeStartX) / (draw_w > 1.0f ? draw_w : 1.0f);
                                        float next_pct = s_resizeStartPct + delta_pct;
                                        if (next_pct < 0.08f) next_pct = 0.08f;
                                        if (next_pct > 0.65f) next_pct = 0.65f;
                                        state->camera_size_pct = next_pct;
                                        c_w = draw_w * state->camera_size_pct;
                                        c_h = c_w / c_aspect;
                                        state->action_settings_changed = true;
                                    } else {
                                        s_resizingCam = false;
                                    }
                                } else if (s_draggingCam) {
                                    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                                        float new_cx = mp.x - s_dragOffset.x;
                                        float new_cy = mp.y - s_dragOffset.y;
                                        if (new_cx < img_min.x) new_cx = img_min.x;
                                        if (new_cy < img_min.y) new_cy = img_min.y;
                                        if (new_cx + c_w > img_min.x + draw_w) new_cx = img_min.x + draw_w - c_w;
                                        if (new_cy + c_h > img_min.y + draw_h) new_cy = img_min.y + draw_h - c_h;
                                        float span_x = (draw_w - c_w > 1.0f) ? (draw_w - c_w) : 1.0f;
                                        float span_y = (draw_h - c_h > 1.0f) ? (draw_h - c_h) : 1.0f;
                                        float px = (new_cx - img_min.x) / span_x;
                                        float py = (new_cy - img_min.y) / span_y;
                                        if (fabsf(px - 0.5f) < 0.025f) { px = 0.5f; new_cx = img_min.x + 0.5f * span_x; snapped_x = true; }
                                        if (fabsf(py - 0.5f) < 0.025f) { py = 0.5f; new_cy = img_min.y + 0.5f * span_y; snapped_y = true; }
                                        state->camera_pos_x = px;
                                        state->camera_pos_y = py;
                                        c_x = new_cx;
                                        c_y = new_cy;
                                        state->action_settings_changed = true;
                                    } else {
                                        s_draggingCam = false;
                                    }
                                }
                            }

                            if (s_draggingCam && snapped_x) {
                                float mid_x = img_min.x + draw_w * 0.5f;
                                draw_list->AddLine(ImVec2(mid_x, img_min.y), ImVec2(mid_x, img_max.y), IM_COL32(56, 189, 248, 170), 1.5f);
                            }
                            if (s_draggingCam && snapped_y) {
                                float mid_y = img_min.y + draw_h * 0.5f;
                                draw_list->AddLine(ImVec2(img_min.x, mid_y), ImVec2(img_max.x, mid_y), IM_COL32(56, 189, 248, 170), 1.5f);
                            }

                            ImVec2 p_min(c_x, c_y);
                            ImVec2 p_max(c_x + c_w, c_y + c_h);

                            float u0 = state->camera_mirror ? 1.0f : 0.0f;
                            float u1 = state->camera_mirror ? 0.0f : 1.0f;
                            float v0 = state->camera_flip_vertical ? 1.0f : 0.0f;
                            float v1 = state->camera_flip_vertical ? 0.0f : 1.0f;
                            ImU32 tint_col = ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, state->camera_opacity));

                            float r_cr = (state->camera_shape == 2) ? (c_w * 0.5f) : ((state->camera_shape == 1) ? state->camera_corner_radius : 0.0f);
                            if (state->camera_glow) {
                                draw_list->AddRect(ImVec2(p_min.x - 3.0f, p_min.y - 3.0f), ImVec2(p_max.x + 3.0f, p_max.y + 3.0f), IM_COL32(14, 165, 233, 95), r_cr + 3.0f, 0, 5.0f);
                            }
                            draw_list->AddImageRounded((ImTextureID)(intptr_t)cam_srv, p_min, p_max, ImVec2(u0, v0), ImVec2(u1, v1), tint_col, r_cr);

                            if (state->camera_border_thickness > 0.0f) {
                                ImU32 b_col = IM_COL32((state->camera_border_color >> 24) & 0xFF, (state->camera_border_color >> 16) & 0xFF, (state->camera_border_color >> 8) & 0xFF, state->camera_border_color & 0xFF);
                                draw_list->AddRect(p_min, p_max, b_col, r_cr, 0, state->camera_border_thickness);
                            }

                            if (over_cam || over_grip || s_draggingCam || s_resizingCam) {
                                draw_list->AddRect(p_min, p_max, IM_COL32(56, 189, 248, 230), 2.0f, 0, 1.5f);
                                ImVec2 g0(p_max.x - 13.0f, p_max.y - 13.0f);
                                draw_list->AddRectFilled(g0, p_max, over_grip || s_resizingCam ? IM_COL32(56, 189, 248, 255) : IM_COL32(14, 165, 233, 210), 2.0f);
                                char hud_buf[48];
                                snprintf(hud_buf, sizeof(hud_buf), "%d%% | %dx%d", (int)(state->camera_size_pct * 100.0f + 0.5f), cam_w, cam_h);
                                ImVec2 hsz = ImGui::CalcTextSize(hud_buf);
                                ImVec2 hb0(p_min.x, p_min.y - hsz.y - 8.0f);
                                if (hb0.y < img_min.y) hb0.y = p_min.y + 4.0f;
                                draw_list->AddRectFilled(hb0, ImVec2(hb0.x + hsz.x + 10.0f, hb0.y + hsz.y + 4.0f), IM_COL32(12, 17, 26, 220), 4.0f);
                                draw_list->AddText(ImVec2(hb0.x + 5.0f, hb0.y + 2.0f), IM_COL32(186, 230, 253, 255), hud_buf);
                                if (over_grip || s_resizingCam) {
                                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);
                                } else {
                                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                                }
                            }
                        }
                    }
                }
                ImGui::EndChild();

                if (side_w > 0.0f) {
                    ImGui::SameLine();
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
                    ImGui::BeginChild("LiveCamStudioPanel", ImVec2(side_w, stage_h), true);
                    {
                        ImGui::TextColored(ImVec4(0.24f, 0.72f, 1.00f, 1.00f), "%s",
                            ic("\xEE\x9C\xA2", blood_tr_ptr(188, lang)));
                        ImGui::Separator();
                        ImGui::Spacing();

                        if (ImGui::Checkbox(blood_tr_ptr(189, lang), &state->camera_enabled)) {
                            state->action_settings_changed = true;
                        }

                        const char* lv_sources[3] = {
                            blood_tr_ptr(190, lang),
                            blood_tr_ptr(191, lang),
                            blood_tr_ptr(192, lang)
                        };
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::Combo("##LvSrcType", &state->camera_source_type, lv_sources, 3)) {
                            state->action_settings_changed = true;
                        }

                        if (state->camera_source_type == 0) {
                            if (state->camera_device_count > 0 && state->camera_device_names) {
                                ImGui::SetNextItemWidth(-1.0f);
                                if (ImGui::Combo("##LvCamDev", &state->camera_device_index, state->camera_device_names, state->camera_device_count)) {
                                    state->action_settings_changed = true;
                                }
                            } else {
                                ImGui::TextDisabled("%s", blood_tr_ptr(193, lang));
                            }
                        } else {
                            ImGui::SetNextItemWidth(-1.0f);
                            if (ImGui::InputText("##LvUrl", state->camera_web_url, sizeof(state->camera_web_url))) {
                                state->action_settings_changed = true;
                            }
                            if (ImGui::SmallButton(blood_tr_ptr(194, lang))) {
                                if (pick_overlay_file_dialog(state->camera_web_url, sizeof(state->camera_web_url), g_hWnd)) {
                                    state->camera_source_type = 2;
                                    state->action_settings_changed = true;
                                    camera_engine_reload_web();
                                }
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton(blood_tr_ptr(195, lang))) {
                                state->action_settings_changed = true;
                                camera_engine_reload_web();
                            }
                        }

                        ImGui::Spacing();
                        ImGui::TextDisabled("%s", blood_tr_ptr(196, lang));
                        const int snap_map[9] = { 3, 5, 2, 6, 8, 7, 1, 4, 0 };
                        const char* snap_lbls[9] = { "TL", "T", "TR", "L", "Free", "R", "BL", "B", "BR" };
                        float gb_w = (ImGui::GetContentRegionAvail().x - 12.0f) / 3.0f;
                        for (int gi = 0; gi < 9; gi++) {
                            if (gi % 3 != 0) ImGui::SameLine();
                            bool active_pos = (state->camera_position == snap_map[gi]);
                            if (active_pos) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.50f, 0.92f, 1.00f));
                            char bid[24];
                            snprintf(bid, sizeof(bid), "%s##LvPos%d", snap_lbls[gi], gi);
                            if (ImGui::Button(bid, ImVec2(gb_w, 24.0f))) {
                                state->camera_position = snap_map[gi];
                                if (snap_map[gi] == 8) {
                                    state->camera_pos_x = 0.5f;
                                    state->camera_pos_y = 0.5f;
                                }
                                state->action_settings_changed = true;
                            }
                            if (active_pos) ImGui::PopStyleColor();
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        const char* lv_shapes[3] = {
                            blood_tr_ptr(197, lang),
                            blood_tr_ptr(198, lang),
                            blood_tr_ptr(199, lang)
                        };
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::Combo("##LvShape", &state->camera_shape, lv_shapes, 3)) {
                            state->action_settings_changed = true;
                        }

                        int sz_pct = (int)(state->camera_size_pct * 100.0f + 0.5f);
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::SliderInt("##LvSize", &sz_pct, 8, 65, blood_tr_ptr(200, lang))) {
                            state->camera_size_pct = (float)sz_pct / 100.0f;
                            state->action_settings_changed = true;
                        }
                        int op_pct = (int)(state->camera_opacity * 100.0f + 0.5f);
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::SliderInt("##LvOpacity", &op_pct, 20, 100, blood_tr_ptr(201, lang))) {
                            state->camera_opacity = (float)op_pct / 100.0f;
                            state->action_settings_changed = true;
                        }
                        if (state->camera_shape == 1) {
                            ImGui::SetNextItemWidth(-1.0f);
                            if (ImGui::SliderFloat("##LvRad", &state->camera_corner_radius, 0.0f, 48.0f, blood_tr_ptr(202, lang))) {
                                state->action_settings_changed = true;
                            }
                        }

                        if (ImGui::Checkbox(blood_tr_ptr(203, lang), &state->camera_mirror)) {
                            state->action_settings_changed = true;
                        }
                        ImGui::SameLine();
                        if (ImGui::Checkbox(blood_tr_ptr(204, lang), &state->camera_flip_vertical)) {
                            state->action_settings_changed = true;
                        }
                        if (ImGui::Checkbox(blood_tr_ptr(205, lang), &state->camera_glow)) {
                            state->action_settings_changed = true;
                        }

                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::SliderFloat("##LvBorder", &state->camera_border_thickness, 0.0f, 10.0f, blood_tr_ptr(206, lang))) {
                            state->action_settings_changed = true;
                        }
                        float bcol[4] = {
                            ((state->camera_border_color >> 24) & 0xFF) / 255.0f,
                            ((state->camera_border_color >> 16) & 0xFF) / 255.0f,
                            ((state->camera_border_color >> 8) & 0xFF) / 255.0f,
                            (state->camera_border_color & 0xFF) / 255.0f
                        };
                        if (ImGui::ColorEdit4(blood_tr_ptr(207, lang), bcol, ImGuiColorEditFlags_NoInputs)) {
                            state->camera_border_color = ((uint32_t)(bcol[0] * 255.0f) << 24) | ((uint32_t)(bcol[1] * 255.0f) << 16) | ((uint32_t)(bcol[2] * 255.0f) << 8) | (uint32_t)(bcol[3] * 255.0f);
                            state->action_settings_changed = true;
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::TextDisabled("%s", blood_tr_ptr(208, lang));
                        const char* lv_filters[6] = {
                            blood_tr_ptr(209, lang),
                            blood_tr_ptr(210, lang),
                            blood_tr_ptr(211, lang),
                            blood_tr_ptr(212, lang),
                            blood_tr_ptr(213, lang),
                            blood_tr_ptr(214, lang)
                        };
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::Combo("##LvFilter", &state->camera_color_filter, lv_filters, 6)) {
                            state->action_settings_changed = true;
                        }
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::SliderFloat("##LvBright", &state->camera_brightness, -0.5f, 0.5f, blood_tr_ptr(215, lang))) {
                            state->action_settings_changed = true;
                        }
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::SliderFloat("##LvCont", &state->camera_contrast, 0.5f, 1.8f, blood_tr_ptr(216, lang))) {
                            state->action_settings_changed = true;
                        }
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::SliderFloat("##LvSat", &state->camera_saturation, 0.0f, 2.0f, blood_tr_ptr(217, lang))) {
                            state->action_settings_changed = true;
                        }
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::SliderFloat("##LvSharp", &state->camera_sharpness, 0.0f, 1.0f, blood_tr_ptr(218, lang))) {
                            state->action_settings_changed = true;
                        }
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::SliderFloat("##LvDenoise", &state->camera_denoise, 0.0f, 1.0f, blood_tr_ptr(219, lang))) {
                            state->action_settings_changed = true;
                        }
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::SliderFloat("##LvVig", &state->camera_vignette, 0.0f, 1.0f, blood_tr_ptr(220, lang))) {
                            state->action_settings_changed = true;
                        }
                        if (ImGui::Checkbox(blood_tr_ptr(221, lang), &state->camera_chroma_key)) {
                            state->action_settings_changed = true;
                        }
                        if (ImGui::SmallButton(blood_tr_ptr(222, lang))) {
                            state->camera_brightness = 0.0f;
                            state->camera_contrast = 1.0f;
                            state->camera_saturation = 1.0f;
                            state->camera_sharpness = 0.25f;
                            state->camera_denoise = 0.25f;
                            state->camera_color_filter = 0;
                            state->camera_vignette = 0.0f;
                            state->camera_chroma_key = false;
                            state->action_settings_changed = true;
                        }
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(ic("\xEE\x9C\x81", blood_tr_ptr(223, lang)))) {
            static bool s_showStreamKey = false;
            static bool s_streamUrlInit = false;
            if (!s_streamUrlInit && state->stream_url[0] == '\0') {
                s_streamUrlInit = true;
                snprintf(state->stream_url, sizeof(state->stream_url), "rtmp:%s%sa.rtmp.youtube.com/live2", "/", "/");
            }
            if (state->stream_bitrate_kbps < 1000) state->stream_bitrate_kbps = 4500;

            ImGui::Spacing();
            float st_total_w = ImGui::GetContentRegionAvail().x;
            float st_total_h = ImGui::GetContentRegionAvail().y;
            float st_gap = ImGui::GetStyle().ItemSpacing.x;
            float st_left_w = st_total_w * 0.64f;
            float st_right_w = st_total_w - st_left_w - st_gap;

            static int s_streamActiveScene = 0;
            static int s_streamTransition = 1;
            static int s_streamTransMs = 450;
            static float s_streamTransProg = 1.0f;
            static bool s_widgetEnabled = false;
            static char s_widgetUrl[512] = "";
            static float s_widgetX = 72.0f;
            static float s_widgetY = 6.0f;
            static float s_widgetW = 24.0f;
            static float s_widgetH = 18.0f;
            static float s_widgetOpacity = 0.92f;
            static int s_streamAudioKbps = 160;
            static int s_streamKeyframe = 2;
            static int s_streamRc = 0;
            static bool s_streamLowLatency = true;
            static bool s_streamReconnect = true;

            if (s_streamTransProg < 1.0f) {
                float step = ImGui::GetIO().DeltaTime / ((float)(s_streamTransMs > 50 ? s_streamTransMs : 50) / 1000.0f);
                s_streamTransProg += step;
                if (s_streamTransProg > 1.0f) s_streamTransProg = 1.0f;
            }

            char hk_st_rec[64];
            char hk_st_live[64];
            format_keybind(&g_keybinds[0], hk_st_rec, sizeof(hk_st_rec));
            format_keybind(&g_keybinds[2], hk_st_live, sizeof(hk_st_live));

            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
            ImGui::BeginChild("StreamConfigCard", ImVec2(st_left_w, st_total_h), true);
            {
                float c_inner_w = ImGui::GetContentRegionAvail().x;
                ImGui::TextColored(theme_accent_color(), "%s",
                    blood_tr_ptr(224, lang));
                ImGui::SameLine(c_inner_w - 110.0f);
                ImVec4 air_col = state->stream_is_live ? ImVec4(0.96f, 0.22f, 0.28f, 1.0f) : ImVec4(0.45f, 0.52f, 0.64f, 1.0f);
                ImGui::TextColored(air_col, "%s", state->stream_is_live
                    ? blood_tr_ptr(225, lang)
                    : blood_tr_ptr(226, lang));
                ImGui::Separator();
                ImGui::Spacing();

                char st_chk_lbl[160];
                snprintf(st_chk_lbl, sizeof(st_chk_lbl), "%s (%s)##StEnChk",
                    blood_tr_ptr(227, lang),
                    hk_st_rec);
                if (ImGui::Checkbox(st_chk_lbl, &state->stream_enabled)) {
                    state->action_settings_changed = true;
                }
                ImGui::Spacing();

                ImGui::TextDisabled("%s", blood_tr_ptr(228, lang));
                float p_btn_w = (c_inner_w - st_gap * 3.0f) / 4.0f;
                const char* svc_names[4] = { "YouTube", "Twitch", "Kick", blood_tr_ptr(229, lang) };
                ImVec4 svc_cols[4] = {
                    ImVec4(0.86f, 0.15f, 0.15f, 1.0f),
                    ImVec4(0.56f, 0.27f, 0.96f, 1.0f),
                    ImVec4(0.18f, 0.72f, 0.24f, 1.0f),
                    ImVec4(0.14f, 0.48f, 0.88f, 1.0f)
                };
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 6.0f));
                for (int si = 0; si < 4; si++) {
                    if (si > 0) ImGui::SameLine();
                    bool active_s = (state->stream_service == si);
                    if (active_s) {
                        ImGui::PushStyleColor(ImGuiCol_Button, svc_cols[si]);
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, svc_cols[si]);
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                    }
                    char sbid[48];
                    snprintf(sbid, sizeof(sbid), "%s##Svc%d", svc_names[si], si);
                    if (ImGui::Button(sbid, ImVec2(p_btn_w, 36.0f))) {
                        state->stream_service = si;
                        if (si == 0) snprintf(state->stream_url, sizeof(state->stream_url), "rtmp:%s%sa.rtmp.youtube.com/live2", "/", "/");
                        else if (si == 1) snprintf(state->stream_url, sizeof(state->stream_url), "rtmp:%s%slive.twitch.tv/app", "/", "/");
                        else if (si == 2) snprintf(state->stream_url, sizeof(state->stream_url), "rtmps:%s%sfa723fc1b171.global-contribute.live-video.net/app", "/", "/");
                        state->action_settings_changed = true;
                    }
                    if (active_s) ImGui::PopStyleColor(3);
                }
                ImGui::PopStyleVar();

                ImGui::Spacing();
                ImGui::TextDisabled("%s", blood_tr_ptr(230, lang));
                ImGui::SetNextItemWidth(c_inner_w);
                ImGui::InputText("##StreamServerUrl", state->stream_url, sizeof(state->stream_url));

                ImGui::Spacing();
                ImGui::TextDisabled("%s", blood_tr_ptr(231, lang));
                float eye_w = 96.0f;
                ImGui::SetNextItemWidth(c_inner_w - eye_w - st_gap);
                ImGuiInputTextFlags key_flags = s_showStreamKey ? 0 : ImGuiInputTextFlags_Password;
                ImGui::InputText("##StreamKeyInput", state->stream_key, sizeof(state->stream_key), key_flags);
                ImGui::SameLine();
                if (ImGui::Button(s_showStreamKey
                        ? blood_tr_ptr(232, lang)
                        : blood_tr_ptr(233, lang),
                        ImVec2(eye_w, 30.0f))) {
                    s_showStreamKey = !s_showStreamKey;
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                ImGui::TextColored(theme_section_color(), "%s",
                    blood_tr_ptr(234, lang));
                float sc_w = (c_inner_w - st_gap * 2.0f) / 3.0f;
                if (s_streamActiveScene == 0) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.50f, 0.92f, 1.0f));
                if (ImGui::Button(blood_tr_ptr(235, lang), ImVec2(sc_w, 32.0f))) {
                    if (s_streamActiveScene != 0) { s_streamActiveScene = 0; s_streamTransProg = 0.0f; }
                }
                if (s_streamActiveScene == 0) ImGui::PopStyleColor();
                ImGui::SameLine();
                if (s_streamActiveScene == 1) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.56f, 0.27f, 0.96f, 1.0f));
                if (ImGui::Button(blood_tr_ptr(236, lang), ImVec2(sc_w, 32.0f))) {
                    if (s_streamActiveScene != 1) { s_streamActiveScene = 1; s_streamTransProg = 0.0f; }
                }
                if (s_streamActiveScene == 1) ImGui::PopStyleColor();
                ImGui::SameLine();
                if (ImGui::Button(blood_tr_ptr(237, lang), ImVec2(sc_w, 32.0f))) {
                    s_streamActiveScene = 1 - s_streamActiveScene;
                    s_streamTransProg = 0.0f;
                }
                const char* tr_names[4] = { "Cut", "Fade", "Slide", "Zoom" };
                ImGui::SetNextItemWidth(c_inner_w * 0.48f);
                ImGui::Combo("##StTransType", &s_streamTransition, tr_names, 4);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(c_inner_w * 0.48f);
                ImGui::SliderInt("##StTransMs", &s_streamTransMs, 100, 1200, "%d ms");
                ImGui::ProgressBar(s_streamTransProg, ImVec2(c_inner_w, 8.0f), "");

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                ImGui::TextColored(theme_section_color(), "%s",
                    blood_tr_ptr(238, lang));
                ImGui::Checkbox(blood_tr_ptr(239, lang), &s_widgetEnabled);
                if (s_widgetEnabled) {
                    ImGui::SetNextItemWidth(c_inner_w);
                    ImGui::InputTextWithHint("##WdUrl", "https://streamlabs.com/alert-box/...", s_widgetUrl, sizeof(s_widgetUrl));
                    ImGui::SetNextItemWidth((c_inner_w - st_gap) * 0.5f);
                    ImGui::SliderFloat("##WdX", &s_widgetX, 0.0f, 100.0f, "X: %.0f%%");
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth((c_inner_w - st_gap) * 0.5f);
                    ImGui::SliderFloat("##WdY", &s_widgetY, 0.0f, 100.0f, "Y: %.0f%%");
                    ImGui::SetNextItemWidth((c_inner_w - st_gap) * 0.5f);
                    ImGui::SliderFloat("##WdW", &s_widgetW, 8.0f, 100.0f, "W: %.0f%%");
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth((c_inner_w - st_gap) * 0.5f);
                    ImGui::SliderFloat("##WdOp", &s_widgetOpacity, 0.1f, 1.0f, "Opacity: %.2f");
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                if (ImGui::Checkbox(blood_tr_ptr(240, lang), &state->stream_record_local)) {
                    state->action_settings_changed = true;
                }
                ImGui::Checkbox(blood_tr_ptr(241, lang), &s_streamLowLatency);
                ImGui::SameLine();
                ImGui::Checkbox(blood_tr_ptr(242, lang), &s_streamReconnect);

                ImGui::SetNextItemWidth(c_inner_w);
                ImGui::SliderInt("##StreamBitrate", &state->stream_bitrate_kbps, 1500, 12000, blood_tr_ptr(243, lang));
                const char* rc_modes[2] = { "CBR", "VBR" };
                ImGui::SetNextItemWidth((c_inner_w - st_gap * 2.0f) / 3.0f);
                ImGui::Combo("##StRc", &s_streamRc, rc_modes, 2);
                ImGui::SameLine();
                ImGui::SetNextItemWidth((c_inner_w - st_gap * 2.0f) / 3.0f);
                ImGui::SliderInt("##StKf", &s_streamKeyframe, 1, 4, "KF: %ds");
                ImGui::SameLine();
                ImGui::SetNextItemWidth((c_inner_w - st_gap * 2.0f) / 3.0f);
                ImGui::SliderInt("##StAudBr", &s_streamAudioKbps, 96, 320, "Audio: %dk");

                float chip_w = (c_inner_w - st_gap * 3.0f) / 4.0f;
                const int presets_br[4] = { 3000, 4500, 6000, 8000 };
                const char* presets_lbl[4] = { "3M (720p30)", "4.5M (720p60)", "6M (1080p)", "8M (HQ)" };
                for (int pi = 0; pi < 4; pi++) {
                    if (pi > 0) ImGui::SameLine();
                    if (ImGui::Button(presets_lbl[pi], ImVec2(chip_w, 28.0f))) {
                        state->stream_bitrate_kbps = presets_br[pi];
                        state->action_settings_changed = true;
                    }
                }

                ImGui::Spacing();
                float act_w = (c_inner_w < 380.0f) ? c_inner_w : 340.0f;
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (c_inner_w - act_w) * 0.5f);
                if (!is_recording) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.16f, 0.25f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.24f, 0.33f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                    char live_lbl[128];
                    snprintf(live_lbl, sizeof(live_lbl), "%s (%s)##GoLiveBtn",
                        blood_tr_ptr(244, lang), hk_st_live);
                    if (ImGui::Button(ic("\xEE\x9C\x81", live_lbl), ImVec2(act_w, 44.0f))) {
                        state->stream_enabled = true;
                        state->action_start_requested = true;
                    }
                    ImGui::PopStyleColor(3);
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.28f, 0.36f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.38f, 0.48f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                    char end_lbl[128];
                    snprintf(end_lbl, sizeof(end_lbl), "%s (%s)##EndLiveBtn",
                        blood_tr_ptr(245, lang), hk_st_live);
                    if (ImGui::Button(ic("\xEE\x9C\x9A", end_lbl), ImVec2(act_w, 44.0f))) {
                        state->action_stop_requested = true;
                    }
                    ImGui::PopStyleColor(3);
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();

            ImGui::SameLine();

            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
            ImGui::BeginChild("StreamGuideCard", ImVec2(st_right_w, st_total_h), true);
            {
                float r_w = ImGui::GetContentRegionAvail().x;
                ImGui::TextColored(theme_section_color(), "%s",
                    blood_tr_ptr(246, lang));
                ImGui::Separator();
                ImGui::Spacing();

                char s_time[32];
                format_duration(state->duration_sec, s_time, sizeof(s_time));
                char s_br[48], s_fps[48], s_drop[48];
                snprintf(s_br, sizeof(s_br), "%u kbps", state->bitrate_kbps);
                snprintf(s_fps, sizeof(s_fps), "%.1f / %d", state->current_fps, state->target_fps);
                snprintf(s_drop, sizeof(s_drop), "%llu", (unsigned long long)state->dropped_frames);

                draw_telemetry_badge("st_time", blood_tr_ptr(247, lang), s_time, state->stream_is_live ? ImVec4(0.96f, 0.25f, 0.30f, 1.0f) : theme_accent_color(), r_w, 46.0f);
                ImGui::Spacing();
                draw_telemetry_badge("st_br", blood_tr_ptr(248, lang), s_br, ImVec4(0.20f, 0.80f, 0.46f, 1.0f), r_w, 46.0f);
                ImGui::Spacing();
                draw_telemetry_badge("st_fps", "FPS", s_fps, ImVec4(0.96f, 0.76f, 0.24f, 1.0f), r_w, 46.0f);
                ImGui::Spacing();
                draw_telemetry_badge("st_drop", blood_tr_ptr(249, lang), s_drop, state->dropped_frames > 0 ? ImVec4(0.96f, 0.30f, 0.30f, 1.0f) : ImVec4(0.55f, 0.64f, 0.76f, 1.0f), r_w, 46.0f);

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                ImGui::TextColored(theme_section_color(), "%s",
                    blood_tr_ptr(250, lang));
                ImGui::Spacing();
                ImGui::TextWrapped("%s", blood_tr_ptr(251, lang));
                ImGui::Spacing();
                ImGui::TextDisabled("%s", blood_tr_ptr(252, lang));
                ImGui::TextDisabled("%s", blood_tr_ptr(253, lang));
                ImGui::TextDisabled("%s", blood_tr_ptr(254, lang));
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(ic("\xEE\x9C\xA2", blood_tr_ptr(255, lang)))) {
            static int s_shotTool = 0;
            static float s_shotColor[4] = { 0.96f, 0.22f, 0.28f, 1.0f };
            static float s_shotThick = 4.0f;
            static ScreenshotFilterConfig s_shotFilters = { 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0 };
            static bool s_shotDrawing = false;
            static char s_shotStatus[192] = "";

            ImGui::Spacing();
            float sh_w = ImGui::GetContentRegionAvail().x;
            float sh_h = ImGui::GetContentRegionAvail().y;
            float sh_gap = ImGui::GetStyle().ItemSpacing.x;
            float sh_side_w = (sh_w > 640.0f) ? 290.0f : 230.0f;
            float sh_canvas_w = sh_w - sh_side_w - sh_gap;

            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
            ImGui::BeginChild("ShotCanvasCard", ImVec2(sh_canvas_w, sh_h), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            {
                void* sh_srv = NULL;
                int img_w = 0, img_h = 0;
                screenshot_set_filters(&s_shotFilters);
                bool has_shot = screenshot_get_dx11_preview(g_pd3dDevice, g_pd3dDeviceContext, &sh_srv, &img_w, &img_h);
                ImVec2 cav = ImGui::GetContentRegionAvail();
                if (has_shot && sh_srv && img_w > 0 && img_h > 0) {
                    float asp = (float)img_w / (float)img_h;
                    float dw = cav.x;
                    float dh = dw / asp;
                    if (dh > cav.y) { dh = cav.y; dw = dh * asp; }
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (cav.x - dw) * 0.5f);
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (cav.y - dh) * 0.5f);
                    ImVec2 p0 = ImGui::GetCursorScreenPos();
                    ImGui::Image((ImTextureID)(intptr_t)sh_srv, ImVec2(dw, dh));
                    bool hovered = ImGui::IsItemHovered();

                    ImVec2 mp = ImGui::GetIO().MousePos;
                    float sx = (mp.x - p0.x) * ((float)img_w / (dw > 1.0f ? dw : 1.0f));
                    float sy = (mp.y - p0.y) * ((float)img_h / (dh > 1.0f ? dh : 1.0f));
                    if (sx < 0.0f) sx = 0.0f;
                    if (sy < 0.0f) sy = 0.0f;
                    if (sx > (float)img_w) sx = (float)img_w;
                    if (sy > (float)img_h) sy = (float)img_h;

                    uint32_t col_rgba = ((uint32_t)(s_shotColor[0] * 255.0f) << 24) |
                                        ((uint32_t)(s_shotColor[1] * 255.0f) << 16) |
                                        ((uint32_t)(s_shotColor[2] * 255.0f) << 8) |
                                        ((uint32_t)(s_shotColor[3] * 255.0f));

                    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        s_shotDrawing = true;
                        screenshot_begin_stroke(s_shotTool, sx, sy, col_rgba, s_shotThick);
                    }
                    if (s_shotDrawing) {
                        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                            screenshot_update_stroke(sx, sy);
                        } else {
                            screenshot_end_stroke();
                            s_shotDrawing = false;
                        }
                    }
                    if (hovered) {
                        ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
                    }
                } else {
                    const char* empty_msg = blood_tr_ptr(256, lang);
                    ImVec2 tsz = ImGui::CalcTextSize(empty_msg);
                    ImGui::SetCursorPosX((cav.x - tsz.x) * 0.5f);
                    ImGui::SetCursorPosY((cav.y - tsz.y) * 0.5f);
                    ImGui::TextDisabled("%s", empty_msg);
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();

            ImGui::SameLine();

            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
            ImGui::BeginChild("ShotToolsCard", ImVec2(sh_side_w, sh_h), true);
            {
                float tw = ImGui::GetContentRegionAvail().x;
                ImGui::TextColored(theme_accent_color(), "%s", blood_tr_ptr(257, lang));
                ImGui::Separator();
                ImGui::Spacing();

                float cap_w = (tw - sh_gap) * 0.5f;
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.48f, 0.88f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                if (ImGui::Button(blood_tr_ptr(258, lang), ImVec2(cap_w, 30.0f))) {
                    screenshot_capture_fullscreen();
                    s_shotStatus[0] = '\0';
                }
                ImGui::SameLine();
                if (ImGui::Button(blood_tr_ptr(259, lang), ImVec2(cap_w, 30.0f))) {
                    screenshot_capture_region_interactive(g_hWnd);
                    s_shotStatus[0] = '\0';
                }
                ImGui::PopStyleColor(2);

                ImGui::Spacing();
                ImGui::TextDisabled("%s", blood_tr_ptr(260, lang));
                const char* tnames[6] = {
                    blood_tr_ptr(261, lang),
                    blood_tr_ptr(262, lang),
                    blood_tr_ptr(263, lang),
                    blood_tr_ptr(264, lang),
                    blood_tr_ptr(265, lang),
                    blood_tr_ptr(266, lang)
                };
                float tb_w = (tw - sh_gap * 2.0f) / 3.0f;
                for (int ti = 0; ti < 6; ti++) {
                    if (ti % 3 != 0) ImGui::SameLine();
                    bool act = (s_shotTool == ti);
                    if (act) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ti == 5 ? ImVec4(0.68f, 0.24f, 0.88f, 1.0f) : ImVec4(0.14f, 0.50f, 0.92f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                    }
                    char tbid[32];
                    snprintf(tbid, sizeof(tbid), "%s##ShTool%d", tnames[ti], ti);
                    if (ImGui::Button(tbid, ImVec2(tb_w, 26.0f))) s_shotTool = ti;
                    if (act) ImGui::PopStyleColor(2);
                }

                ImGui::Spacing();
                ImGui::ColorEdit4(blood_tr_ptr(267, lang), s_shotColor, ImGuiColorEditFlags_NoInputs);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##ShThick", &s_shotThick, 2.0f, 20.0f, blood_tr_ptr(268, lang));

                if (ImGui::Button(blood_tr_ptr(269, lang), ImVec2(cap_w, 24.0f))) {
                    screenshot_undo_annotation();
                }
                ImGui::SameLine();
                if (ImGui::Button(blood_tr_ptr(270, lang), ImVec2(cap_w, 24.0f))) {
                    screenshot_clear_annotations();
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::TextDisabled("%s", blood_tr_ptr(271, lang));
                const char* spresets[6] = {
                    blood_tr_ptr(272, lang),
                    blood_tr_ptr(273, lang),
                    blood_tr_ptr(274, lang),
                    blood_tr_ptr(275, lang),
                    blood_tr_ptr(276, lang),
                    blood_tr_ptr(277, lang)
                };
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::Combo("##ShPreset", &s_shotFilters.color_preset, spresets, 6);
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##ShBr", &s_shotFilters.brightness, -0.4f, 0.4f, blood_tr_ptr(278, lang));
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##ShCt", &s_shotFilters.contrast, 0.5f, 1.8f, blood_tr_ptr(279, lang));
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##ShSt", &s_shotFilters.saturation, 0.0f, 2.0f, blood_tr_ptr(280, lang));
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##ShSharp", &s_shotFilters.sharpness, 0.0f, 1.0f, blood_tr_ptr(281, lang));
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##ShVig", &s_shotFilters.vignette, 0.0f, 1.0f, blood_tr_ptr(282, lang));
                float fx_w = (tw - sh_gap * 2.0f) / 3.0f;
                if (ImGui::Button(blood_tr_ptr(283, lang), ImVec2(fx_w, 26.0f))) {
                    s_shotFilters.brightness = 0.04f;
                    s_shotFilters.contrast = 1.12f;
                    s_shotFilters.saturation = 1.15f;
                    s_shotFilters.sharpness = 0.35f;
                    s_shotFilters.vignette = 0.0f;
                    s_shotFilters.color_preset = 0;
                }
                ImGui::SameLine();
                if (ImGui::Button(blood_tr_ptr(284, lang), ImVec2(fx_w, 26.0f))) {
                    s_shotFilters.brightness = -0.02f;
                    s_shotFilters.contrast = 1.24f;
                    s_shotFilters.saturation = 1.08f;
                    s_shotFilters.sharpness = 0.25f;
                    s_shotFilters.vignette = 0.45f;
                    s_shotFilters.color_preset = 2;
                }
                ImGui::SameLine();
                if (ImGui::Button(blood_tr_ptr(285, lang), ImVec2(fx_w, 26.0f))) {
                    s_shotFilters.brightness = 0.0f;
                    s_shotFilters.contrast = 1.0f;
                    s_shotFilters.saturation = 1.0f;
                    s_shotFilters.sharpness = 0.0f;
                    s_shotFilters.vignette = 0.0f;
                    s_shotFilters.color_preset = 0;
                }
                ImGui::TextDisabled(blood_tr_ptr(286, lang), screenshot_get_annotation_count());
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##ShSp", &s_shotFilters.sharpness, 0.0f, 1.0f, blood_tr_ptr(287, lang));
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##ShVg", &s_shotFilters.vignette, 0.0f, 1.0f, blood_tr_ptr(288, lang));

                ImGui::Spacing();
                ImGui::BeginDisabled(!screenshot_has_image());
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.62f, 0.36f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                if (ImGui::Button(blood_tr_ptr(289, lang), ImVec2(cap_w, 30.0f))) {
                    char spath[512] = { 0 };
                    if (screenshot_save_png(state->output_dir, spath, sizeof(spath))) {
                        snprintf(s_shotStatus, sizeof(s_shotStatus), "%s", blood_tr_ptr(290, lang));
                        show_saved_recording_toast(spath, state->output_dir, 0.0, lang);
                    }
                }
                ImGui::PopStyleColor(2);
                ImGui::SameLine();
                if (ImGui::Button(blood_tr_ptr(291, lang), ImVec2(cap_w, 30.0f))) {
                    if (screenshot_copy_to_clipboard(g_hWnd)) {
                        snprintf(s_shotStatus, sizeof(s_shotStatus), "%s", blood_tr_ptr(292, lang));
                    }
                }
                ImGui::EndDisabled();
                if (s_shotStatus[0] != '\0') {
                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.24f, 0.86f, 0.50f, 1.0f), "%s", s_shotStatus);
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(ic("\xEE\x9C\x93", blood_tr_ptr(293, lang)))) {
            ImGui::Spacing();

            if (ImGui::BeginTabBar("SettingsSubTabs")) {
                if (ImGui::BeginTabItem(ic("\xEE\x9F\x88", blood_tr_ptr(294, lang)))) {
                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
                    ImGui::BeginChild("VideoSettingsCard", ImVec2(0, 0), true);
                    {
                        ImGui::TextColored(theme_section_color(), "%s",
                            blood_tr_ptr(295, lang));
                        ImGui::Spacing();

                        // Mouse Cursor Capture toggle
                        if (ImGui::Checkbox(
                            blood_tr_ptr(296, lang),
                            &state->capture_cursor)) {
                            state->action_settings_changed = true;
                        }
                        ImGui::Spacing();

                        // Output Resolution Scaler
                        const char* res_labels[] = {
                            blood_tr_ptr(297, lang),
                            "1080p (1920x1080) Full HD",
                            "720p (1280x720) HD",
                            "480p (854x480) SD"
                        };
                        if (ImGui::Combo(
                            blood_tr_ptr(298, lang),
                            &state->output_resolution, res_labels, 4)) {
                            state->action_settings_changed = true;
                        }

                        // Color Range Selector
                        const char* color_range_labels[] = {
                            blood_tr_ptr(299, lang),
                            blood_tr_ptr(300, lang)
                        };
                        if (ImGui::Combo(
                            blood_tr_ptr(301, lang),
                            &state->color_range, color_range_labels, 2)) {
                            state->action_settings_changed = true;
                        }

                        bool low_end_changed = false;
                        if (ImGui::Checkbox(
                                blood_tr_ptr(302, lang),
                                &state->low_end_mode)) {
                            low_end_changed = true;
                        }
                        ImGui::TextDisabled("%s",
                            blood_tr_ptr(303, lang));
                        if (low_end_changed) {
                            state->action_settings_changed = true;
                            if (state->low_end_mode) {
                                state->output_resolution = 1;
                                state->target_fps = 30;
                                state->encoder_preset = 0;
                                if ((state->encoder_caps_mask & (1 << 6)) != 0) {
                                    state->encoder_choice = 0;
                                    state->qsv_low_power = true;
                                    state->qsv_async_depth = 4;
                                } else if ((state->encoder_caps_mask & (1 << 11)) != 0) {
                                    state->encoder_choice = 4;
                                    state->wmf_hw_encoding = true;
                                } else if ((state->encoder_caps_mask & ((1 << 0) | (1 << 3))) != 0) {
                                    state->encoder_choice = 3;
                                }
                            }
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::TextColored(theme_section_color(), "%s",
                            blood_tr_ptr(304, lang));
                        ImGui::Spacing();

                        // 1. Dynamic filtered backends based on detected hardware
                        static bool s_show_all_encoders = false;
                        bool has_qsv_h264 = (state->encoder_caps_mask & (1 << 6)) != 0;
                        bool has_qsv_hevc = (state->encoder_caps_mask & (1 << 7)) != 0;
                        bool has_nvenc    = (state->encoder_caps_mask & ((1 << 0) | (1 << 1) | (1 << 2))) != 0;
                        bool has_amf      = (state->encoder_caps_mask & ((1 << 3) | (1 << 4) | (1 << 5))) != 0;
                        bool has_wmf_h264 = (state->encoder_caps_mask & (1 << 11)) != 0;

                        struct FilteredEncoderChoice {
                            int id;
                            const char* label_supported;
                            const char* label_unsupported;
                            bool supported;
                        };

                        FilteredEncoderChoice all_choices[8] = {
                            { 0, "QuickSync H.264 (Intel QSV) [Hardware]", "QuickSync H.264 (Intel QSV) [Unsupported]", has_qsv_h264 },
                            { 1, "QuickSync HEVC (Intel QSV) [Hardware]", "QuickSync HEVC (Intel QSV) [Unsupported]", has_qsv_hevc },
                            { 2, "Intel Media SDK (oneVPL / QSV Hardware)", "Intel Media SDK (oneVPL) [Unsupported]", has_qsv_h264 },
                            { 3, "FFmpeg Hardware Encoders (NVENC / AMF)", "FFmpeg Hardware (NVENC/AMF) [No NVENC/AMF GPU]", has_nvenc || has_amf },
                            { 4, "Windows Media Foundation (WMF / IMFTransform)", "Windows Media Foundation (WMF) [Unsupported]", has_wmf_h264 },
                            { 5, "OpenH264 (Cisco Baseline)", "OpenH264 (Cisco Baseline)", true },
                            { 6, "libx264 (Software CPU)", "libx264 (Software CPU)", true },
                            { 7, "Motion JPEG (MJPEG)", "Motion JPEG (MJPEG)", true }
                        };

                        const char* avail_labels[8];
                        int avail_ids[8];
                        int avail_count = 0;
                        int current_filtered_idx = 0;

                        for (int i = 0; i < 8; i++) {
                            if (s_show_all_encoders || all_choices[i].supported) {
                                if (all_choices[i].id == state->encoder_choice) {
                                    current_filtered_idx = avail_count;
                                }
                                avail_ids[avail_count] = all_choices[i].id;
                                avail_labels[avail_count] = all_choices[i].supported ? all_choices[i].label_supported : all_choices[i].label_unsupported;
                                avail_count++;
                            }
                        }

                        if (avail_count == 0) {
                            avail_ids[0] = 6;
                            avail_labels[0] = "libx264 (Software CPU)";
                            avail_count = 1;
                            current_filtered_idx = 0;
                        }

                        if (ImGui::Combo(
                            blood_tr_ptr(305, lang),
                            &current_filtered_idx, avail_labels, avail_count)) {
                            state->encoder_choice = avail_ids[current_filtered_idx];
                            state->action_settings_changed = true;
                        }

                        bool current_is_supported = false;
                        for (int i = 0; i < 8; i++) {
                            if (all_choices[i].id == state->encoder_choice && all_choices[i].supported) {
                                current_is_supported = true;
                                break;
                            }
                        }

                        if (current_is_supported) {
                            ImGui::TextColored(ImVec4(0.20f, 0.85f, 0.35f, 1.00f), "%s",
                                blood_tr_ptr(306, lang));
                        } else {
                            ImGui::TextColored(ImVec4(1.00f, 0.40f, 0.20f, 1.00f), "%s",
                                blood_tr_ptr(307, lang));
                        }

                        if (ImGui::Checkbox(
                            blood_tr_ptr(308, lang),
                            &s_show_all_encoders)) {
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::TextColored(ImVec4(0.20f, 0.65f, 1.00f, 1.00f), "%s",
                            blood_tr_ptr(309, lang));
                        ImGui::Spacing();

                        if (state->encoder_choice == 0 || state->encoder_choice == 1) {
                            const char* qsv_presets[] = { "veryfast", "faster", "fast", "medium", "slow" };
                            if (ImGui::Combo(blood_tr_ptr(310, lang), &state->qsv_preset, qsv_presets, 5)) {
                                state->action_settings_changed = true;
                            }
                            if (ImGui::Checkbox(blood_tr_ptr(311, lang), &state->qsv_low_power)) {
                                state->action_settings_changed = true;
                            }
                            if (ImGui::SliderInt(blood_tr_ptr(312, lang), &state->qsv_async_depth, 1, 4)) {
                                state->action_settings_changed = true;
                            }
                        } else if (state->encoder_choice == 2) {
                            const char* msdk_codecs[] = { "H.264 (AVC)", "HEVC (H.265)", "Motion JPEG (MJPEG)" };
                            if (ImGui::Combo(blood_tr_ptr(313, lang), &state->intel_msdk_codec, msdk_codecs, 3)) {
                                state->action_settings_changed = true;
                            }
                            if (ImGui::Checkbox(blood_tr_ptr(314, lang), &state->qsv_low_power)) {
                                state->action_settings_changed = true;
                            }
                            if (ImGui::SliderInt(blood_tr_ptr(315, lang), &state->qsv_async_depth, 1, 4)) {
                                state->action_settings_changed = true;
                            }
                        } else if (state->encoder_choice == 3) {
                            const char* hw_engines[] = {
                                blood_tr_ptr(316, lang),
                                "NVIDIA NVENC",
                                "AMD AMF"
                            };
                            if (ImGui::Combo(blood_tr_ptr(317, lang), &state->ffmpeg_hw_engine, hw_engines, 3)) {
                                state->action_settings_changed = true;
                            }
                            const char* hw_codecs[] = { "H.264 (AVC)", "HEVC (H.265)", "AV1" };
                            if (ImGui::Combo(blood_tr_ptr(318, lang), &state->ffmpeg_hw_codec, hw_codecs, 3)) {
                                state->action_settings_changed = true;
                            }
                            const char* hw_presets[] = { "P1 (Fastest / Lowest Latency)", "P2 (Fast)", "P4 (Medium / Balanced)", "P6 (High Quality)", "P7 (Max Quality)" };
                            if (ImGui::Combo(blood_tr_ptr(319, lang), &state->ffmpeg_hw_preset, hw_presets, 5)) {
                                state->action_settings_changed = true;
                            }
                            if (ImGui::Checkbox(blood_tr_ptr(320, lang), &state->ffmpeg_hw_zerolatency)) {
                                state->action_settings_changed = true;
                            }
                        } else if (state->encoder_choice == 4) {
                            const char* wmf_codecs[] = { "H.264 (via MediaFoundation)", "HEVC (via MediaFoundation)" };
                            if (ImGui::Combo(blood_tr_ptr(321, lang), &state->wmf_codec, wmf_codecs, 2)) {
                                state->action_settings_changed = true;
                            }
                            const char* wmf_rc_modes[] = {
                                "CBR (Constant Bitrate)",
                                "Peak Constrained VBR",
                                "Unconstrained VBR",
                                "Quality Mode",
                                "Low Delay VBR"
                            };
                            if (ImGui::Combo(blood_tr_ptr(322, lang), &state->wmf_rate_control, wmf_rc_modes, 5)) {
                                state->action_settings_changed = true;
                            }
                            const char* wmf_scenarios[] = {
                                "Display Remoting (Desktop / Game Capture)",
                                "Live Streaming",
                                "Camera Record",
                                "Archive"
                            };
                            if (ImGui::Combo(blood_tr_ptr(323, lang), &state->wmf_scenario, wmf_scenarios, 4)) {
                                state->action_settings_changed = true;
                            }
                            if (ImGui::SliderInt(blood_tr_ptr(324, lang), &state->wmf_quality, 1, 100)) {
                                state->action_settings_changed = true;
                            }
                            if (ImGui::Checkbox(blood_tr_ptr(325, lang), &state->wmf_hw_encoding)) {
                                state->action_settings_changed = true;
                            }
                        } else if (state->encoder_choice == 5) {
                            const char* op_profiles[] = { "Constrained Baseline (Cisco)", "Main Profile", "High Profile" };
                            if (ImGui::Combo(blood_tr_ptr(326, lang), &state->openh264_profile, op_profiles, 3)) {
                                state->action_settings_changed = true;
                            }
                            const char* op_slices[] = { "1 Slice (Single Thread)", "2 Slices (Dual Thread)", "4 Slices (Quad Parallel)" };
                            if (ImGui::Combo(blood_tr_ptr(327, lang), &state->openh264_slices, op_slices, 3)) {
                                state->action_settings_changed = true;
                            }
                            const char* op_rc[] = { "Bitrate Mode", "Quality Mode" };
                            if (ImGui::Combo(blood_tr_ptr(328, lang), &state->openh264_rc_mode, op_rc, 2)) {
                                state->action_settings_changed = true;
                            }
                        } else if (state->encoder_choice == 6) {
                            const char* x264_presets[] = { "Ultrafast", "Superfast", "Veryfast", "Faster", "Fast", "Medium", "Slow" };
                            if (ImGui::Combo(blood_tr_ptr(329, lang), &state->x264_preset, x264_presets, 7)) {
                                state->action_settings_changed = true;
                            }
                            const char* x264_tunes[] = { "Zero Latency (Game recording)", "Film", "Animation" };
                            if (ImGui::Combo(blood_tr_ptr(330, lang), &state->x264_tune, x264_tunes, 3)) {
                                state->action_settings_changed = true;
                            }
                            const char* x264_profs[] = { "High", "Main", "Baseline" };
                            if (ImGui::Combo(blood_tr_ptr(331, lang), &state->x264_profile, x264_profs, 3)) {
                                state->action_settings_changed = true;
                            }
                            const char* x264_thr[] = { "Auto CPU Threads", "1 Thread", "2 Threads", "4 Threads", "8 Threads" };
                            if (ImGui::Combo(blood_tr_ptr(332, lang), &state->x264_threads, x264_thr, 5)) {
                                state->action_settings_changed = true;
                            }
                        } else if (state->encoder_choice == 7) {
                            if (ImGui::SliderInt(blood_tr_ptr(333, lang), &state->mjpeg_quality, 1, 31)) {
                                state->action_settings_changed = true;
                            }
                            const char* huff_tables[] = { "Optimal Huffman Table (Better Compression)", "Default Standard Table (Faster)" };
                            if (ImGui::Combo(blood_tr_ptr(334, lang), &state->mjpeg_huffman, huff_tables, 2)) {
                                state->action_settings_changed = true;
                            }
                            const char* mjpeg_ranges[] = { "Full Range PC (0-255)", "Limited TV (16-235)" };
                            if (ImGui::Combo(blood_tr_ptr(335, lang), &state->mjpeg_color_range, mjpeg_ranges, 2)) {
                                state->action_settings_changed = true;
                            }
                            ImGui::TextColored(ImVec4(0.35f, 0.88f, 0.55f, 1.00f), "%s",
                                blood_tr_ptr(336, lang));
                        }

                        if (state->encoder_choice != 7) {
                            ImGui::Spacing();
                            const char* rate_modes[] = {
                                blood_tr_ptr(337, lang),
                                blood_tr_ptr(338, lang),
                                blood_tr_ptr(339, lang)
                            };
                            if (ImGui::Combo(
                                blood_tr_ptr(340, lang),
                                &state->rate_control, rate_modes, 3)) {
                                state->action_settings_changed = true;
                            }

                            if (state->rate_control == 0 || state->rate_control == 1) {
                                int mbps = (int)(state->target_bitrate_kbps / 1000);
                                if (mbps < 2) mbps = 15;
                                const char* bitrate_slider_title = (state->rate_control == 1)
                                    ? blood_tr_ptr(341, lang)
                                    : blood_tr_ptr(342, lang);
                                if (ImGui::SliderInt(bitrate_slider_title, &mbps, 2, 80, "%d Mbps")) {
                                    state->target_bitrate_kbps = (uint32_t)(mbps * 1000);
                                    state->action_settings_changed = true;
                                }

                                ImGui::TextDisabled("%s", blood_tr_ptr(343, lang));
                                ImGui::SameLine();
                                if (ImGui::SmallButton("6M (720p)")) { state->target_bitrate_kbps = 6000; state->action_settings_changed = true; }
                                ImGui::SameLine();
                                if (ImGui::SmallButton("12M (1080p 30fps)")) { state->target_bitrate_kbps = 12000; state->action_settings_changed = true; }
                                ImGui::SameLine();
                                if (ImGui::SmallButton("18M (1080p 60fps)")) { state->target_bitrate_kbps = 18000; state->action_settings_changed = true; }
                                ImGui::SameLine();
                                if (ImGui::SmallButton(blood_tr_ptr(344, lang))) { state->target_bitrate_kbps = 30000; state->action_settings_changed = true; }
                            } else {
                                if (state->quality_cqp < 10 || state->quality_cqp > 40) state->quality_cqp = 20;
                                if (ImGui::SliderInt(
                                    blood_tr_ptr(345, lang),
                                    &state->quality_cqp, 14, 32)) {
                                    state->action_settings_changed = true;
                                }
                            }

                            int gop_options[] = { 1, 2, 3, 5 };
                            const char* gop_labels[] = { "1 s", "2 s (Recommended)", "3 s", "5 s" };
                            int current_gop_idx = 1;
                            for (int i = 0; i < 4; i++) {
                                if (gop_options[i] == state->keyframe_interval_secs) current_gop_idx = i;
                            }
                            if (ImGui::Combo(
                                blood_tr_ptr(346, lang),
                                &current_gop_idx, gop_labels, 4)) {
                                state->keyframe_interval_secs = gop_options[current_gop_idx];
                                state->action_settings_changed = true;
                            }
                        }

const char* container_formats[] = {
                            blood_tr_ptr(347, lang),
                            blood_tr_ptr(348, lang),
blood_tr_ptr(349, lang),
                            blood_tr_ptr(350, lang),
                            blood_tr_ptr(351, lang),
                            blood_tr_ptr(352, lang),
                            blood_tr_ptr(353, lang),
                            blood_tr_ptr(354, lang)
                        };
                        if (ImGui::Combo(
                            blood_tr_ptr(355, lang),
                            &state->container_format, container_formats, 8)) {
                            state->action_settings_changed = true;
                        }

                        // Frame Rate: Full range from 10 FPS up to user's monitor refresh rate (max_hz)
                        if (ImGui::SliderInt(
                            blood_tr_ptr(356, lang),
                            &state->target_fps, 10, max_hz, "%d FPS")) {
                            if (state->target_fps < 10) state->target_fps = 10;
                            if (state->target_fps > max_hz) state->target_fps = max_hz;
                            state->action_settings_changed = true;
                        }

                        ImGui::TextDisabled(
                            blood_tr_ptr(357, lang),
                            max_hz, max_hz);
                        ImGui::SameLine();
                        int preset_fps[] = { 10, 20, 30, 60, 120 };
                        for (int i = 0; i < 5; i++) {
                            if (preset_fps[i] < max_hz) {
                                char pbuf[24];
                                snprintf(pbuf, sizeof(pbuf), "%d FPS", preset_fps[i]);
                                if (ImGui::SmallButton(pbuf)) {
                                    state->target_fps = preset_fps[i];
                                    state->action_settings_changed = true;
                                }
                                ImGui::SameLine();
                            }
                        }
                        {
                            char max_buf[32];
                            snprintf(max_buf, sizeof(max_buf), "%d FPS (Max)", max_hz);
                            if (ImGui::SmallButton(max_buf)) {
                                state->target_fps = max_hz;
                                state->action_settings_changed = true;
                            }
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::Text("%s", blood_tr_ptr(358, lang));
                        ImGui::InputText("##OutputDir", state->output_dir, sizeof(state->output_dir));
                        ImGui::SameLine();
                        if (ImGui::Button(blood_tr_ptr(359, lang))) {
                            if (pick_folder_dialog(state->output_dir, sizeof(state->output_dir), g_hWnd)) {
                                state->action_settings_changed = true;
                            }
                        }
                        ImGui::SameLine();
                        if (ImGui::Button(blood_tr_ptr(360, lang))) {
                            state->action_open_folder_requested = true;
                        }
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                    ImGui::EndTabItem();
                }

                if (ImGui::BeginTabItem(ic("\xEE\x9D\xA7", blood_tr_ptr(361, lang)))) {
                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
                    ImGui::BeginChild("AudioSettingsCard", ImVec2(0, 0), true);
                    {
                        ImGui::TextColored(theme_section_color(), "%s",
                            blood_tr_ptr(362, lang));
                        ImGui::Spacing();

                        // System Audio & Output Device
                        if (ImGui::Checkbox(
                            blood_tr_ptr(363, lang),
                            &state->record_system_audio)) {
                            state->action_settings_changed = true;
                        }
                        if (state->record_system_audio) {
                            if (state->audio_output_count > 0 && state->audio_output_names != NULL) {
                                if (ImGui::Combo(
                                    blood_tr_ptr(364, lang),
                                    &state->selected_audio_output, state->audio_output_names, state->audio_output_count)) {
                                    state->action_settings_changed = true;
                                }
                            }
                            int sys_vol_percent = (int)(state->system_volume * 100.0f + 0.5f);
                            if (ImGui::SliderInt(
                                blood_tr_ptr(365, lang),
                                &sys_vol_percent, 0, 200, "%d%%")) {
                                state->system_volume = (float)sys_vol_percent / 100.0f;
                                state->action_settings_changed = true;
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("100%##sys")) {
                                state->system_volume = 1.0f;
                                state->action_settings_changed = true;
                            }
                            ImGui::PushID("SetSysAudio");
                            render_process_audio_controls(state, lang);
                            ImGui::PopID();
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        // Microphone & Input Device
                        if (ImGui::Checkbox(
                            blood_tr_ptr(366, lang),
                            &state->record_microphone)) {
                            state->action_settings_changed = true;
                        }
                        if (state->record_microphone) {
                            if (state->audio_input_count > 0 && state->audio_input_names != NULL) {
                                if (ImGui::Combo(
                                    blood_tr_ptr(367, lang),
                                    &state->selected_audio_input, state->audio_input_names, state->audio_input_count)) {
                                    state->action_settings_changed = true;
                                }
                            }
                            int mic_vol_percent = (int)(state->mic_volume * 100.0f + 0.5f);
                            if (ImGui::SliderInt(
                                blood_tr_ptr(368, lang),
                                &mic_vol_percent, 0, 200, "%d%%")) {
                                state->mic_volume = (float)mic_vol_percent / 100.0f;
                                state->action_settings_changed = true;
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("100%##mic")) {
                                state->mic_volume = 1.0f;
                                state->action_settings_changed = true;
                            }
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::TextColored(theme_section_color(), "%s",
                            blood_tr_ptr(369, lang));

                        if (ImGui::Checkbox(
                            blood_tr_ptr(370, lang),
                            &state->record_system_audio2)) {
                            state->action_settings_changed = true;
                        }
                        if (state->record_system_audio2) {
                            if (state->audio_output_count > 0 && state->audio_output_names != NULL) {
                                if (ImGui::Combo(
                                    blood_tr_ptr(371, lang),
                                    &state->selected_audio_output2, state->audio_output_names, state->audio_output_count)) {
                                    state->action_settings_changed = true;
                                }
                            }
                            int sys2_vol_percent = (int)(state->system_volume2 * 100.0f + 0.5f);
                            if (ImGui::SliderInt(
                                blood_tr_ptr(372, lang),
                                &sys2_vol_percent, 0, 200, "%d%%")) {
                                state->system_volume2 = (float)sys2_vol_percent / 100.0f;
                                state->action_settings_changed = true;
                            }
                            ImGui::SameLine();
                            ImGui::ProgressBar(state->record_system_audio2 ? state->sys_audio_level2 : 0.0f, ImVec2(90, 16), "");
                        }

                        if (ImGui::Checkbox(
                            blood_tr_ptr(373, lang),
                            &state->record_microphone2)) {
                            state->action_settings_changed = true;
                        }
                        if (state->record_microphone2) {
                            if (state->audio_input_count > 0 && state->audio_input_names != NULL) {
                                if (ImGui::Combo(
                                    blood_tr_ptr(374, lang),
                                    &state->selected_audio_input2, state->audio_input_names, state->audio_input_count)) {
                                    state->action_settings_changed = true;
                                }
                            }
                            int mic2_vol_percent = (int)(state->mic_volume2 * 100.0f + 0.5f);
                            if (ImGui::SliderInt(
                                blood_tr_ptr(375, lang),
                                &mic2_vol_percent, 0, 200, "%d%%")) {
                                state->mic_volume2 = (float)mic2_vol_percent / 100.0f;
                                state->action_settings_changed = true;
                            }
                            ImGui::SameLine();
                            ImGui::ProgressBar(state->record_microphone2 ? state->mic_audio_level2 : 0.0f, ImVec2(90, 16), "");
                        }

                        ImGui::TextDisabled("%s",
                            blood_tr_ptr(376, lang));

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::TextColored(theme_section_color(), "%s",
                            blood_tr_ptr(377, lang));
                        ImGui::Spacing();

                        if (ImGui::Checkbox(
                            blood_tr_ptr(378, lang),
                            &state->mic_noise_suppression)) {
                            state->action_settings_changed = true;
                        }
                        if (state->mic_noise_suppression) {
                            const char* set_ns_modes[2] = {
                                blood_tr_ptr(379, lang),
                                blood_tr_ptr(380, lang)
                            };
                            if (ImGui::Combo(blood_tr_ptr(381, lang), &state->mic_ns_mode, set_ns_modes, 2)) {
                                state->action_settings_changed = true;
                            }
                            int ns_pct = (int)(state->mic_ns_strength * 100.0f + 0.5f);
                            if (ImGui::SliderInt(
                                blood_tr_ptr(382, lang),
                                &ns_pct, 0, 100, "%d%%")) {
                                state->mic_ns_strength = (float)ns_pct / 100.0f;
                                state->action_settings_changed = true;
                            }
                            ImGui::TextDisabled("%s",
                                blood_tr_ptr(383, lang));
                        }

                        if (ImGui::Checkbox(
                            blood_tr_ptr(384, lang),
                            &state->mic_compressor)) {
                            state->action_settings_changed = true;
                        }
                        if (state->mic_compressor) {
                            int comp_pct = (int)(state->mic_comp_amount * 100.0f + 0.5f);
                            if (ImGui::SliderInt(
                                blood_tr_ptr(385, lang),
                                &comp_pct, 0, 100, "%d%%")) {
                                state->mic_comp_amount = (float)comp_pct / 100.0f;
                                state->action_settings_changed = true;
                            }
                        }

                        {
                            int gain_db = (int)(state->mic_gain_db + (state->mic_gain_db >= 0 ? 0.5f : -0.5f));
                            if (ImGui::SliderInt(
                                blood_tr_ptr(386, lang),
                                &gain_db, -12, 24, "%d dB")) {
                                state->mic_gain_db = (float)gain_db;
                                state->action_settings_changed = true;
                            }
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::TextColored(theme_section_color(), "%s",
                            blood_tr_ptr(387, lang));
                        ImGui::Spacing();

                        if (ImGui::Checkbox(
                            blood_tr_ptr(388, lang),
                            &state->sys_clarity_filter)) {
                            state->action_settings_changed = true;
                        }
                        if (ImGui::Checkbox(
                            blood_tr_ptr(389, lang),
                            &state->sys_compressor)) {
                            state->action_settings_changed = true;
                        }
                        if (state->sys_compressor) {
                            int scomp_pct = (int)(state->sys_comp_amount * 100.0f + 0.5f);
                            if (ImGui::SliderInt(
                                blood_tr_ptr(390, lang),
                                &scomp_pct, 0, 100, "%d%%")) {
                                state->sys_comp_amount = (float)scomp_pct / 100.0f;
                                state->action_settings_changed = true;
                            }
                        }
                        {
                            int sgain_db = (int)(state->sys_gain_db + (state->sys_gain_db >= 0 ? 0.5f : -0.5f));
                            if (ImGui::SliderInt(
                                blood_tr_ptr(391, lang),
                                &sgain_db, -12, 18, "%d dB")) {
                                state->sys_gain_db = (float)sgain_db;
                                state->action_settings_changed = true;
                            }
                        }

                        // Separate Tracks
                        if (ImGui::Checkbox(
                            blood_tr_ptr(392, lang),
                            &state->separate_audio_tracks)) {
                            state->action_settings_changed = true;
                        }
                        ImGui::TextDisabled("%s",
                            blood_tr_ptr(393, lang));

                        ImGui::Spacing();

                        // Standalone Audio File (.wav)
                        if (ImGui::Checkbox(
                            blood_tr_ptr(394, lang),
                            &state->save_separate_audio_file)) {
                            state->action_settings_changed = true;
                        }
                        ImGui::TextDisabled("%s",
                            blood_tr_ptr(395, lang));
                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();
                        render_app_audio_mixer_ui(lang);
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                    ImGui::EndTabItem();
                }

                if (ImGui::BeginTabItem(ic("\xEE\x9C\xA2", blood_tr_ptr(396, lang)))) {
                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
                    ImGui::BeginChild("CameraSettingsCard", ImVec2(0, 0), true);
                    render_camera_controls(state, lang);
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                    ImGui::EndTabItem();
                }

                if (ImGui::BeginTabItem(ic("\xEE\x9D\x8C", blood_tr_ptr(397, lang)))) {
                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
                    ImGui::BeginChild("HotkeysSettingsCard", ImVec2(0, 0), true);
                    {
                        ImGui::TextColored(theme_section_color(), "%s",
                            blood_tr_ptr(398, lang));
                        ImGui::Spacing();

                        const char* bind_labels[5] = {
                            blood_tr_ptr(399, lang),
                            blood_tr_ptr(400, lang),
                            blood_tr_ptr(401, lang),
                            blood_tr_ptr(402, lang),
                            blood_tr_ptr(403, lang)
                        };

                        for (int bi = 0; bi < 5; bi++) {
                            char kb_text[96];
                            if (g_listeningKeybind == bi) {
                                snprintf(kb_text, sizeof(kb_text), "%s",
                                    blood_tr_ptr(404, lang));
                            } else {
                                format_keybind(&g_keybinds[bi], kb_text, sizeof(kb_text));
                            }
                            ImGui::AlignTextToFramePadding();
                            ImGui::Text("%s", bind_labels[bi]);
                            ImGui::SameLine(280.0f);
                            bool is_list = (g_listeningKeybind == bi);
                            if (is_list) {
                                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.42f, 0.12f, 1.0f));
                                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                            }
                            char bid[64];
                            snprintf(bid, sizeof(bid), "%s##KeyBind%d", kb_text, bi);
                            if (ImGui::Button(bid, ImVec2(240.0f, 26.0f))) {
                                g_listeningKeybind = is_list ? -1 : bi;
                            }
                            if (is_list) ImGui::PopStyleColor(2);
                        }
                        ImGui::Spacing();
                        if (ImGui::SmallButton(blood_tr_ptr(405, lang))) {
                            g_keybinds[0] = { 0, VK_F9, false };
                            g_keybinds[1] = { MOD_CONTROL | MOD_SHIFT, 'P', false };
                            g_keybinds[2] = { MOD_CONTROL | MOD_SHIFT, 'L', false };
                            g_keybinds[3] = { MOD_CONTROL | MOD_SHIFT, 'S', false };
                            g_keybinds[4] = { MOD_CONTROL | MOD_SHIFT, 'F', false };
                            g_listeningKeybind = -1;
                            reregister_all_keybinds();
                        }
                        ImGui::TextDisabled("%s", blood_tr_ptr(406, lang));

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::TextColored(theme_section_color(), "%s",
                            blood_tr_ptr(407, lang));
                        ImGui::Spacing();

                        if (ImGui::Checkbox(
                            blood_tr_ptr(408, lang),
                            &state->show_overlay_indicator)) {
                            state->action_settings_changed = true;
                        }
                        ImGui::TextDisabled("%s",
                            blood_tr_ptr(409, lang));
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                    ImGui::EndTabItem();
                }

                if (ImGui::BeginTabItem(ic("\xEE\x9D\xB4", blood_tr_ptr(410, lang)))) {
                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme_card_bg());
                    ImGui::BeginChild("LangSettingsCard", ImVec2(0, 470), true);
                    {
                        ImGui::TextColored(theme_section_color(), "%s",
                            blood_tr_ptr(411, lang));
                        ImGui::Spacing();

                        const char* languages[] = {
                            "English (US)",
                            "Українська",
                            "中文 (简体)",
                            "Deutsch",
                            "Français",
                            "Polski",
                            "Português (Brasil)",
                            "中文 (繁體)",
                            "日本語",
                            "한국어",
                            "Română (Moldova)",
                            "Română",
                            "Español",
                            "Norsk",
                            "English (UK)",
                            "हिन्दी",
                            "العربية",
                            "עברית"
                        };
                        if (ImGui::Combo("##LanguageCombo", &state->language, languages, 18)) {
                            state->action_language_changed = true;
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::TextColored(theme_section_color(), "%s",
                            blood_tr_ptr(412, lang));
                        ImGui::Spacing();
                        if (ImGui::Checkbox(blood_tr_ptr(413, lang), &state->close_to_tray)) {
                            g_closeToTray = state->close_to_tray;
                            state->action_settings_changed = true;
                        }
                        ImGui::TextDisabled("%s",
                            blood_tr_ptr(414, lang));

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::TextColored(ImVec4(0.24f, 0.72f, 1.00f, 1.00f), "%s",
                            blood_tr_ptr(415, lang));
                        ImGui::Spacing();
                        ImGui::TextColored(ImVec4(0.35f, 0.88f, 0.55f, 1.00f),
                            "%s: v" LIFESCREEN_VERSION,
                            blood_tr_ptr(416, lang));

                        LONG set_u_st = InterlockedCompareExchange(&g_updateState, 0, 0);
                        LONG set_u_pct = InterlockedCompareExchange(&g_updateProgressPct, 0, 0);
                        if (g_latestVersion[0] != '\0') {
                            ImGui::Text("%s: v%s",
                                blood_tr_ptr(417, lang),
                                g_latestVersion);
                        } else if (set_u_st == 1) {
                            ImGui::TextDisabled("%s", blood_tr_ptr(418, lang));
                        }

                        ImGui::Spacing();
                        if (ImGui::Button(ic("\xEE\x9C\xAC", blood_tr_ptr(419, lang)))) {
                            start_update_check();
                        }
                        if (set_u_st == 3) {
                            ImGui::SameLine();
                            char btn_up[64];
                            snprintf(btn_up, sizeof(btn_up), "%s v%s", blood_tr_ptr(420, lang), g_latestVersion);
                            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.62f, 0.36f, 1.00f));
                            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.16f, 0.74f, 0.44f, 1.00f));
                            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                            if (ImGui::Button(ic("\xEE\xA2\x96", btn_up))) {
                                start_update_download();
                            }
                            ImGui::PopStyleColor(3);
                        } else if (set_u_st == 4) {
                            ImGui::Spacing();
                            char pbuf[32];
                            snprintf(pbuf, sizeof(pbuf), "%ld%%", (long)set_u_pct);
                            ImGui::ProgressBar((float)set_u_pct / 100.0f, ImVec2(260.0f, 18.0f), pbuf);
                        } else if (set_u_st == 2) {
                            ImGui::SameLine();
                            ImGui::TextColored(ImVec4(0.24f, 0.84f, 0.48f, 1.00f), "%s",
                                blood_tr_ptr(421, lang));
                        } else if (set_u_st == 6) {
                            ImGui::SameLine();
                            ImGui::TextColored(ImVec4(0.96f, 0.65f, 0.20f, 1.00f), "%s",
                                blood_tr_ptr(422, lang));
                        }
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                    ImGui::EndTabItem();
                }

                ImGui::EndTabBar();
            }

            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::End();

    if (g_toastVisible) {
        if ((int32_t)(GetTickCount() - g_toastUntilTick) >= 0) {
            g_toastVisible = false;
        } else {
            float tw = 370.0f;
            float th = 76.0f;
            ImGui::SetNextWindowPos(ImVec2((float)win_w - tw - 18.0f, (float)win_h - th - 18.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(tw, th), ImGuiCond_Always);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, g_uiTheme == 2 ? ImVec4(0.98f, 0.99f, 1.00f, 0.98f) : ImVec4(0.08f, 0.13f, 0.19f, 0.97f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.18f, 0.78f, 0.46f, 0.95f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
            ImGui::Begin("##SavedToast", NULL,
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
            ImGui::TextColored(ImVec4(0.20f, 0.86f, 0.50f, 1.00f), "%s",
                ic("\xEE\xA2\xB7", blood_tr_ptr(423, lang)));
            ImGui::SameLine(tw - 34.0f);
            if (ImGui::SmallButton("X##CloseToast")) {
                g_toastVisible = false;
            }
            char sub_line[200];
            snprintf(sub_line, sizeof(sub_line), "%s  (%.1f MB)", g_toastFilename[0] ? g_toastFilename : "recording", g_toastSizeMb);
            ImGui::TextDisabled("%s", sub_line);
            if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    reveal_file_in_explorer(g_toastPath, state->output_dir);
                    g_toastVisible = false;
                }
            }
            ImGui::End();
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(2);
        }
    }

    bool should_enable_preview = preview_tab_active && !g_previewPaused && !(g_hWnd && IsIconic(g_hWnd));
    if (!should_enable_preview && g_previewEnabled) {
        if (g_previewCsInit) EnterCriticalSection(&g_previewCs);
        if (g_pPreviewSRV) { g_pPreviewSRV->Release(); g_pPreviewSRV = NULL; }
        if (g_pPreviewTexture) { g_pPreviewTexture->Release(); g_pPreviewTexture = NULL; }
        reset_preview_shared_cache();
        g_previewWidth = 0;
        g_previewHeight = 0;
        if (g_previewCsInit) LeaveCriticalSection(&g_previewCs);
    }
    g_previewEnabled = should_enable_preview;
}

void imgui_window_present(void) {
    if (g_skipCurrentFrameRender || (g_hWnd && IsIconic(g_hWnd))) {
        Sleep(25);
        return;
    }

    ImGui::Render();
    ImVec4 wbg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    const float clear_color[4] = { wbg.x, wbg.y, wbg.z, 1.00f };
    g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, NULL);
    g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear_color);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    HRESULT hr = g_pSwapChain->Present(1, 0);

    if (hr == DXGI_STATUS_OCCLUDED) {
        Sleep(30);
    } else if (g_hWnd && GetForegroundWindow() != g_hWnd) {
        Sleep(25);
    }
}

void imgui_window_get_size(int* out_width, int* out_height) {
    RECT rect;
    if (GetClientRect(g_hWnd, &rect)) {
        *out_width = rect.right - rect.left;
        *out_height = rect.bottom - rect.top;
    }
}

void imgui_window_destroy(void) {
    if (g_micTestThread) {
        InterlockedExchange(&g_micTestRunning, 0);
        WaitForSingleObject(g_micTestThread, 500);
        CloseHandle(g_micTestThread);
        g_micTestThread = NULL;
    }
    if (g_trayIconAdded && g_hWnd) {
        NOTIFYICONDATAW nid;
        ZeroMemory(&nid, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd = g_hWnd;
        nid.uID = 1001;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        g_trayIconAdded = false;
    }
    screenshot_engine_shutdown();
    if (g_hOverlayWnd) {
        DestroyWindow(g_hOverlayWnd);
        g_hOverlayWnd = NULL;
    }
    UnregisterClassA("LifeScreenOverlayClass", GetModuleHandle(NULL));

    UnregisterHotKey(g_hWnd, 101);
    UnregisterHotKey(g_hWnd, 102);

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    cleanup_render_target();
    reset_preview_shared_cache();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = NULL; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = NULL; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = NULL; }

    if (g_hWnd) {
        DestroyWindow(g_hWnd);
        g_hWnd = NULL;
    }
}

bool imgui_window_poll_start_hotkey(void) {
    bool triggered = g_hotkey_start_triggered;
    g_hotkey_start_triggered = false;
    if (g_listeningKeybind < 0) {
        bool down0 = keybind_combo_down(&g_keybinds[0]);
        if (down0 && !g_keybinds[0].was_down) triggered = true;
        g_keybinds[0].was_down = down0;

        bool down2 = keybind_combo_down(&g_keybinds[2]);
        if (down2 && !g_keybinds[2].was_down) g_hotkey_stream_triggered = true;
        g_keybinds[2].was_down = down2;

        bool down3 = keybind_combo_down(&g_keybinds[3]);
        if (down3 && !g_keybinds[3].was_down) g_hotkey_shot_region_triggered = true;
        g_keybinds[3].was_down = down3;

        bool down4 = keybind_combo_down(&g_keybinds[4]);
        if (down4 && !g_keybinds[4].was_down) g_hotkey_shot_full_triggered = true;
        g_keybinds[4].was_down = down4;
    }
    return triggered;
}

bool imgui_window_poll_pause_hotkey(void) {
    bool triggered = g_hotkey_pause_triggered;
    g_hotkey_pause_triggered = false;
    if (g_listeningKeybind < 0) {
        bool down1 = keybind_combo_down(&g_keybinds[1]);
        if (down1 && !g_keybinds[1].was_down) triggered = true;
        g_keybinds[1].was_down = down1;
    }
    return triggered;
}
