<div align="center">

<img src="resources/icon.png" width="180" height="180" alt="LifeScreen Cat Mascot & App Icon" style="border-radius: 36px; box-shadow: 0 10px 30px rgba(0, 200, 255, 0.35);" />

# 🎬 LifeScreen

### Ultra-Low Overhead Zero-Copy Screen, Game & Stream Recorder in Blood

[![Blood](https://img.shields.io/badge/Blood-0.0.25-E11D48?style=for-the-badge)](https://blood-lang.org)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0078D6?style=for-the-badge&logo=windows&logoColor=white)](https://microsoft.com)
[![DirectX](https://img.shields.io/badge/Graphics-DirectX%2011%20%2F%20DXGI-107C41?style=for-the-badge&logo=directx&logoColor=white)](https://learn.microsoft.com/en-us/windows/win32/direct3d11/atcon-effects)
[![FFmpeg](https://img.shields.io/badge/Encoder-NVENC%20%7C%20AMF%20%7C%20QSV%20%7C%20x264-007808?style=for-the-badge&logo=ffmpeg&logoColor=white)](https://ffmpeg.org)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue?style=for-the-badge)](LICENSE)

[![Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20Project-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/meowlab)
[![Monobank](https://img.shields.io/badge/Monobank-Jar%20Donate-000000?style=for-the-badge&logo=monobank&logoColor=white)](https://send.monobank.ua/jar/7cQ5hJtFDy)
[![YouTube](https://img.shields.io/badge/YouTube-Become%20a%20Member-FF0000?style=for-the-badge&logo=youtube&logoColor=white)](https://www.youtube.com/@Baneronetwo/join)

**LifeScreen** is an ultra-lightweight, hardware-accelerated screen, window, game recorder, live streamer, and screenshot studio built with **Blood (`0.0.25`)** and native **C/C++** engines. With a Zero-Copy GPU pipeline, decoupled capture/encoder/audio threads, and a compact **~1.8 MB** main executable, LifeScreen records up to 240 FPS smoothly even on low-end laptops.

[Key Features](#-key-features) • [Comparison](#-why-lifescreen-comparison-with-others) • [Architecture](#-zero-copy-architecture) • [Getting Started](#-getting-started) • [Tech Stack](#-technical-specifications) • [License](#-license)

</div>

---

## ⚡ Why LifeScreen? (Comparison with Others)

| Feature / Metric | 🎬 **LifeScreen** | 🎥 **OBS Studio** | 🟢 **NVIDIA ShadowPlay** | 🎮 **Xbox Game Bar** |
| :--- | :---: | :---: | :---: | :---: |
| **Primary Language** | **Blood 0.0.25 + C11 / C++17** | C++ / Qt6 | C++ / Proprietary | C# / UWP / WinRT |
| **Main Executable** | **~1.8 MB** (+ `145 KB` hook DLL) | ~450 MB – 1.2 GB | ~800 MB | Built-in Windows bloat |
| **Idle Memory (RAM)** | **~28 MB** | ~250 MB – 600 MB | ~180 MB | ~150 MB – 300 MB |
| **Gaming FPS Impact** | **< 1–2%** | 5–15% | 2–4% | 5–12% |
| **Hardware Encoders** | **QSV / NVENC / AMF / WMF / OpenH264 / x264 / MJPEG** | Yes, heavy scene compositor | NVIDIA GPUs only | Generic |
| **GPU Texture Pipeline** | **Direct3D 11 Zero-Copy + Game Hook** | Compositor render pass | Private NVFBC hook | DWM shared compositor |
| **Audio Mixing** | **WASAPI + Per-Process + AI Bark Denoiser** | Multi-source bus | System + Mic | Basic OS mixer |
| **Crash Protection** | **Live Matroska (MKV) Muxing** | MKV / MP4 | MP4 | MP4 |
| **Localization** | **18 Languages** | Community packs | Driver locale | OS locale |

---

## 🌟 Key Features

- **3-Thread Zero-Copy Pipeline**: Decoupled `capture` → `encoder` → `muxer` + dedicated `audio` thread with MMCSS (`Games` / `Pro Audio`) scheduling, frame ring buffer, and `DXGI_ERROR_ACCESS_LOST` auto-recovery.
- **Three Capture Modes**:
  1. **Full Display** via DXGI Desktop Duplication.
  2. **Window Capture** via Windows Graphics Capture (WGC) with automatic OpenGL fallback handling.
  3. **Game Hook** via `lifescreen_hook64.dll` (D3D11/D3D12 shared textures, OpenGL/Vulkan aware).
- **Audio Studio**:
  - Dual system + dual microphone capture (up to 4 individual tracks + Track 0 mix).
  - Standalone `_system.wav` recording option.
  - Per-process audio isolation or exclusion (`process_audio`).
  - Real-time DSP chain (`VoiceChain` / `SystemChain`): high-pass filter, noise gate, compressor, and 16-band FFT **AI Bark Denoiser**.
  - Idle audio level metering before recording starts.
- **Webcam & Overlay Compositor**: Live position, shape, border, chroma key, brightness/contrast/saturation/sharpness/denoise filters, and Web overlay source.
- **Live Streaming**: RTMP / RTMPS / SRT streaming with scene transitions, platform presets, web widgets, and simultaneous local recording.
- **Screenshot Studio**: Region/full screenshots with annotations, blur, highlight, sharpness, vignette, and presets.
- **Built-in Updater & System Tray**: Checks GitHub Releases for the latest version, displays notifications with quick folder jump, and supports configurable hotkeys.
- **18 Languages**: English (US/UK), Українська, 中文 (简体/繁體), Deutsch, Français, Polski, Português (Brasil), 日本語, 한국어, Română (Moldova/România), Español, Norsk, हिन्दी, العربية, עברית.

---

## 🏗️ Zero-Copy Architecture

```
┌────────────────────────────────────────────────────────────────────────┐
│                        CAPTURE SOURCES (10 - 240 FPS)                  │
│   [DXGI Desktop Duplication]   [Windows Graphics Capture]   [Game Hook]│
└────────────────────┬───────────────────────┬───────────────────────┬───┘
                     │                       │                       │
                     ▼                       ▼                       ▼
             ┌───────────────────────────────────────────────────────┐
             │        Direct3D 11 Surface Texture (VRAM)             │
             │        + Webcam & Overlay Compositing                 │
             └───────────────────────────┬───────────────────────────┘
                                         │
                                         ▼
             ┌───────────────────────────────────────────────────────┐
             │     Bounded SPSC Frame Ring (Capture -> Encoder)      │
             │     + Dedicated Audio Thread (WASAPI + AI DSP)        │
             └───────────────────────────┬───────────────────────────┘
                                         │
                                         ▼
             ┌───────────────────────────────────────────────────────┐
             │    QSV | NVENC | AMF | WMF | OpenH264 | x264 | MJPEG  │
             └───────────────────────────┬───────────────────────────┘
                                         │
                                         ▼
             ┌───────────────────────────────────────────────────────┐
             │     MKV / MP4 / MOV / WebM + RTMP/SRT Live Stream     │
             └───────────────────────────────────────────────────────┘
```

---

## 🚀 Getting Started

### Prerequisites

- **OS**: Windows 10 (Build 19041+) or Windows 11 x64
- **Toolchain**: **Blood `0.0.25`** + **LLVM Clang** (with Visual Studio / Windows SDK for native linking)
- **Runtime DLLs**: FFmpeg shared runtime (`avcodec-63.dll`, `avformat-63.dll`, `avutil-61.dll`, `swresample-7.dll`, `swscale-10.dll`)

### 1. Clone the repository
```bash
git clone https://github.com/lifescreen-recorder/Code.git
cd Code
```

### 2. Check and run unit tests
```powershell
blood check
blood test --engine vm
```

### 3. Build LifeScreen (Release)
```powershell
New-Item -ItemType Directory -Path blood-out\bin -Force | Out-Null
blood build --release -o blood-out\bin\lifescreen.exe
clang++ -shared -O2 -std=c++17 -I src\platform\windows\hook src\platform\windows\hook\hook_main.cpp -o blood-out\bin\lifescreen_hook64.dll -ld3d11 -ld3d12 -ldxgi -lkernel32 -luser32 -lgdi32
Copy-Item vendor\ffmpeg\bin\*.dll blood-out\bin\ -Force
Copy-Item resources\* blood-out\bin\resources\ -Force
```

### 4. Run
```powershell
.\blood-out\bin\lifescreen.exe
```
CLI diagnostic modes:
- `.\blood-out\bin\lifescreen.exe --cli` — probe encoders, monitors, windows, WAV header, and language mapping.
- `.\blood-out\bin\lifescreen.exe --ui-test` — launch GUI for 2.5s and exit cleanly.
- `.\blood-out\bin\lifescreen.exe --headless` — record a 3-second headless MKV verification clip.

---

## ⚙️ Technical Specifications

- **Core / CLI / Tests**: Blood `0.0.25` (`src_blood/*.blood`, `package.blood`)
- **Native Engines**: C11 / C++17 (`src_blood/native/ls_host.cpp`, `audio_dsp_engine.cpp`, `src/encoders/ffmpeg_bridge.c`, `src/platform/windows/*.c/*.cpp`, `src/ui/imgui_bridge.cpp`)
- **Capture APIs**: DXGI 1.2 Desktop Duplication, Windows.Graphics.Capture (WGC), D3D11/D3D12 Game Hook DLL, WASAPI Loopback & Per-Process Audio
- **Video Encoders**: Intel QSV, NVIDIA NVENC, AMD AMF, Intel Media SDK, Windows Media Foundation (WMF), OpenH264, `libx264`, MJPEG
- **Audio Codec**: AAC-LC (192 kbps, 48 kHz stereo) + optional standalone `_system.wav`
- **Containers**: MKV, MP4, MOV, WebM, WMV, FLV, F4V, M2TS

---

## 📄 License

LifeScreen is free and open-source software licensed under the **[GNU General Public License v3.0 (GPL-3.0)](LICENSE)**.

<div align="center">
  <sub>Built with Blood 0.0.25 & C/C++ for gamers, creators, and streamers.</sub>
</div>
