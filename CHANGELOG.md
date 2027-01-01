## [v0.1.6] - 2027-01-01

### Changes:
* feat(blood): extract 424 i18n strings, replace C++ DSP with Blood FFT engine, move UI themes/telemetry/semver to Blood ([ee071db](https://github.com/lifescreen-recorder/Code/commit/ee071db89815cf3ad67d44cd1f958f84236dab8a)) by @BANSAFAn
* feat(blood): migrate DSP math, resampler, 18-lang locale, stream presets, and 8 @export bindings to Blood ([1f51f85](https://github.com/lifescreen-recorder/Code/commit/1f51f855ad95edbe4a471824f7bb1cd4995e4843)) by @BANSAFAn
* feat(tray,i18n,installer): close-to-tray setting, OS locale auto-detect, modern animated installer ([c49b115](https://github.com/lifescreen-recorder/Code/commit/c49b115aa3f7e445e65338079dc574e7c55309c6)) by @BANSAFAn
* fix(ci): allow Clang 20 with MSVC 14.52 STL headers on windows-latest ([2eee41b](https://github.com/lifescreen-recorder/Code/commit/2eee41bbfd57a33e99c1d014f460ec20afdcb8d2)) by @BANSAFAn
* chore: sync version 0.1.5, hide console on GUI launch, update README and POSIX stubs ([d9694a5](https://github.com/lifescreen-recorder/Code/commit/d9694a51407c570261331e684816c3c45de5a3d3)) by @BANSAFAn
* chore: remove custom encoder, complete Zig-to-Blood migration, switch CI/CD to Blood ([5dc8f1e](https://github.com/lifescreen-recorder/Code/commit/5dc8f1e2bfb740998dcfa5ead25bd5add162eb92)) by @BANSAFAn
* fix(stability): WASAPI device-lost reconnect, atomic audio-done sync, pause math, and SEH crash log ([1abe841](https://github.com/lifescreen-recorder/Code/commit/1abe84102e89e5f083b4b5f067c397bb9f6d6c05)) by @BANSAFAn
* perf(qneo): zero-alloc 64-bit tile deltas, single-pass I420, DXGI capture, and WASAPI silence sync ([73dc11f](https://github.com/lifescreen-recorder/Code/commit/73dc11f614f5fa5ae848cad68cba890f71a16c62)) by @BANSAFAn
* fix(qneo): record real wall-clock fps_milli and mux WASAPI 48kHz stereo audio into mp4 ([c0de2b5](https://github.com/lifescreen-recorder/Code/commit/c0de2b57dbea138e40204be24e6e9647fd37fbac)) by @BANSAFAn
* feat(codec,ui): fix full-color I420 Y/U/V in QNEOqwyenxen and integrate into app encoder menu ([539f8f6](https://github.com/lifescreen-recorder/Code/commit/539f8f6a285d06999e62b2ebcf4d48940031815a)) by @BANSAFAn
* feat(codec): add QNEOqwyenxen v2.1.0 multi-frame .qneo recorder and FFmpeg .mp4 transcoder ([83e3131](https://github.com/lifescreen-recorder/Code/commit/83e3131ad271fd4bc0bc802182587450e0c56003)) by @BANSAFAn
* feat(codec): upgrade QNEOqwyenxen to v2.0.0 with 16x16 tile-delta, I420 4:2:0, PSNR, and live screen bench ([2f9aff1](https://github.com/lifescreen-recorder/Code/commit/2f9aff192768377996803415b1e30d8babe7f609)) by @BANSAFAn
* feat(codec): add QNEOqwyenxen v1.0.0 adaptive Blood codec and 1080p benchmark ([83b09f8](https://github.com/lifescreen-recorder/Code/commit/83b09f8b5c6de8bf13e649cc4709feb1071748d9)) by @BANSAFAn
* feat(ui,codec,stability): dynamic keybind labels, stream scenes/widgets, photo tools, LSV1 codec, and DXGI recovery ([363b209](https://github.com/lifescreen-recorder/Code/commit/363b209f61c8d363fc3b70ced2960ff2acb87ad0)) by @BANSAFAn
* feat(blood): build full release LifeScreen v0.1.5 with Blood 0.0.25, ImGui DX11, FFmpeg D3D11VA, WGC, and WASAPI ([4d921b4](https://github.com/lifescreen-recorder/Code/commit/4d921b466095f5068ec8c4b4a52cf9bb6ebc95d8)) by @BANSAFAn
* feat(blood): add window source picker, mic detection/dshow recording, and clickable tray notifications ([a8f9673](https://github.com/lifescreen-recorder/Code/commit/a8f9673e6a29fd1717648cd5751269029b3ac507)) by @BANSAFAn
* feat(blood): build full dark studio UI with hotkeys, live stream, config persistence, and i18n ([5330ea1](https://github.com/lifescreen-recorder/Code/commit/5330ea1dcec489e99fea65f55d16f1d40d99a7f0)) by @BANSAFAn
* feat(blood): add rounded dark UI buttons, FPS selector, timer, and FFmpeg MKV recording ([ba5ce3c](https://github.com/lifescreen-recorder/Code/commit/ba5ce3c29ce26ebdbb5c9922abdcc41fbced9675)) by @BANSAFAn
* feat(blood): polish dark Win32 UI, tray actions, and add Inno Setup script ([c40d0ca](https://github.com/lifescreen-recorder/Code/commit/c40d0ca89b2f4aff91921469e4e8e5fa1f6a57a4)) by @BANSAFAn
* feat(blood): add Win32 GUI window, system tray, and CLI mode ([88136ff](https://github.com/lifescreen-recorder/Code/commit/88136ff93456bd4d32f2f67329ca2804aa16b5b7)) by @BANSAFAn
* feat(blood): port core modules and Win32 GDI/QPC FFI bridge ([e8f2765](https://github.com/lifescreen-recorder/Code/commit/e8f276510e1a23923cec56932c83d859b3682477)) by @BANSAFAn
* fix(ci): filter missing Inno Setup language files and enforce installer build check ([4d2ae6b](https://github.com/lifescreen-recorder/Code/commit/4d2ae6bddc0bbc8a775a792a72af5870d8295491)) by @BANSAFAn

## [v0.1.5] - 2026-12-27

### Changes:
* feat(installer): add 14 official Inno Setup 6 languages ([c7d3acd](https://github.com/lifescreen-recorder/Code/commit/c7d3acd5b366415dcbcd6d94a74d64d2253e0318)) by @BANSAFAn
* docs: add Ko-fi, Monobank and YouTube funding links and README badges ([94bdc51](https://github.com/lifescreen-recorder/Code/commit/94bdc51df24607fb4dd1ff9757f695da9cabd91f)) by @BANSAFAn
* feat(hotkeys,screenshot): add customizable global keybinds for record/stream/screenshots and built-in Screenshot Studio with region snip, annotations, blur, filters, PNG save and clipboard copy ([b4dd3c3](https://github.com/lifescreen-recorder/Code/commit/b4dd3c3da3c8d23b1c12275c56c7d7a3c32a1533)) by @BANSAFAn
* feat(stream,tray,i18n,ui): add RTMP/RTMPS/SRT live streaming tab, system tray menu, 18 languages with font fallbacks, separate mic/system WAV export, and fix UI clipping ([5ce8ea2](https://github.com/lifescreen-recorder/Code/commit/5ce8ea246c5aa9e03c3107877782cb9280a4abaf)) by @BANSAFAn
* perf(encoder,ci,ui): improve NVENC/QSV/x264 quality, set D3D11 BT.709 color space, slim Windows DLLs with lzma2/ultra64, and polish themed UI ([3f2ef1b](https://github.com/lifescreen-recorder/Code/commit/3f2ef1ba3a81f2552a8074de24d64b49d23abb8d)) by @BANSAFAn
* feat(ui): add Live Webcam Studio panel, GitHub auto-updater with version display, and clickable recording-saved notifications ([12643a7](https://github.com/lifescreen-recorder/Code/commit/12643a7cf996a0d9ddb138fcc6397ccfd129c433)) by @BANSAFAn

## [v0.1.4] - 2026-12-11

### Changes:
* feat(ui,stability,ci): upgrade to Dear ImGui v1.93, add vector icons and themes, complete localization, harden capture/audio recovery, and fix CI FFmpeg download ([764f604](https://github.com/lifescreen-recorder/Code/commit/764f6043f3475c9c43f9153f2aea3447a0c7149e)) by @BANSAFAn

## [v0.1.3] - 2026-12-11

### Changes:
* Merge pull request #6 from lifescreen-recorder/fix/release-ffmpeg-download ([47ae823](https://github.com/lifescreen-recorder/Code/commit/47ae82364417e9a956d79c4c0eb54010c60a2f04)) by @BANERONETWo
* fix(ci): update FFmpeg shared build URL ([58810e3](https://github.com/lifescreen-recorder/Code/commit/58810e3334ec2d238150b49281cb66cc8417b672)) by @BANSAFAn

## [v0.1.2] - 2026-12-08

### Changes:
* fix(sync): anchor video pts to wall clock, fix audio packet loss, drift and pause desync, reduce timer spin ([6a4c581](https://github.com/lifescreen-recorder/Code/commit/6a4c5811b2e627b49dfb2a713457c05fee62fa8a)) by @BANSAFAn
* Add OpenGL/Vulkan capture, webcam filters and drag positioning, web overlay loader, per-process audio capture and AI noise suppression ([fcbc810](https://github.com/lifescreen-recorder/Code/commit/fcbc810c48a83e407c9ca57428fb1202a72564ad)) by @BANSAFAn
* perf(engine): add wddm gpu priority, mmcss, cached vp views, 3-slot async staging, and gpu tile compression ([3115d29](https://github.com/lifescreen-recorder/Code/commit/3115d29ccfc15be2d032098f90d69eccf56d0099)) by @BANSAFAn
* fix(camera): fix rgb32 alpha channel, stride, d3d11 owner context, and border color order ([d91599f](https://github.com/lifescreen-recorder/Code/commit/d91599f46207c2589f3ba5384811c49492fd8708)) by @BANSAFAn
* feat(camera): add webcam and web overlay with live preview and d3d11 compositing ([051f25f](https://github.com/lifescreen-recorder/Code/commit/051f25fa51b6f515d4dd593ea4f30818f2321ea0)) by @BANSAFAn
* perf(video): fix 60fps drops, cursor duplication, add audio dsp testing, embed app icon and polish ui ([f44590d](https://github.com/lifescreen-recorder/Code/commit/f44590d6cf0d3f780573cd18ceb2a31d73231257)) by @BANSAFAn
* feat: add weak-PC 1080p30 optimization, multi-track audio capture, and voice DSP chain ([3ef95d8](https://github.com/lifescreen-recorder/Code/commit/3ef95d8485bb2bb0086d6e424b59ab2a038cefbd)) by @BANSAFAn
* Merge pull request #4 from lifescreen-recorder/copilot/lifescreen-recorderimprove-screen-optimization ([d68f47d](https://github.com/lifescreen-recorder/Code/commit/d68f47d79ea24f17f00cd70f6dc96c0f748227d0)) by @BANERONETWo
* Optimize preview copy and harden game frame sizing ([fb51812](https://github.com/lifescreen-recorder/Code/commit/fb5181280478922759b054e9b02a361e91c86727)) by @copilot-swe-agent[bot]
* Fix WGC full-frame capture resizing ([3f256db](https://github.com/lifescreen-recorder/Code/commit/3f256dbf6da9aaedd2c56e1563977abb8fa6a9dd)) by @copilot-swe-agent[bot]
* Initial plan ([dc1f989](https://github.com/lifescreen-recorder/Code/commit/dc1f9899489917d3fab0fb87de85cfec5c6b6403)) by @copilot-swe-agent[bot]

## [v0.1.1] - 2026-10-28

### Changes:
* feat(ui,i18n): display dynamic current version, allow 10..monitor Hz FPS slider, and add ZH/DE/FR/PL translations ([7c5d96f](https://github.com/lifescreen-recorder/Code/commit/7c5d96f3298da34000d1dd71f1ad61cca9de0736)) by @BANSAFAn
* debug(startup): cache encoder probe and write startup.log diagnostics to %LOCALAPPDATA%\LifeScreen ([d4f05b6](https://github.com/lifescreen-recorder/Code/commit/d4f05b695e1d7c2741dc085329a53201da322aae)) by @BANSAFAn
* chore: remove temporary debug logs ([99798c5](https://github.com/lifescreen-recorder/Code/commit/99798c5e55147a3991a54ffb5c2d841cf978e436)) by @BANSAFAn
* fix(build): target baseline x86-64 CPU on Windows to prevent 0xC000001D illegal-instruction crash on startup ([b8750a8](https://github.com/lifescreen-recorder/Code/commit/b8750a8d1e700084fc83d2cd3095cd3cbfba5ae2)) by @BANSAFAn
* perf(eco-30fps): 1GB RAM optimizations, zero-cost CFR repeat pacing, WGC frame drain, and on-demand Live Preview tab ([4882f6b](https://github.com/lifescreen-recorder/Code/commit/4882f6bb6d6ac76c8ef219053c43cc97b9ef796a)) by @BANSAFAn
* fix(capture): release preview DXGI duplication before start and fix WGC GUIDs ([5fcfe12](https://github.com/lifescreen-recorder/Code/commit/5fcfe12ae1b6e1b2d976f32a2b0a2f82461a6042)) by @BANSAFAn
* perf: eliminate background CPU spinning and throttle preview during gameplay ([5160cbe](https://github.com/lifescreen-recorder/Code/commit/5160cbea94805bfb579ce8d887e2e8dcdc526edf)) by @lifescreen-recorder
* perf(encoder): implement zero-copy D3D11 Video Processor for 4K GPU recording on low-end CPUs ([d64afda](https://github.com/lifescreen-recorder/Code/commit/d64afda65c01ac31f36ad83c4087a227c113fdcb)) by @lifescreen-recorder
* feat(preview): add real-time GPU screen preview viewport and optimize screen capture pacing ([979b7f4](https://github.com/lifescreen-recorder/Code/commit/979b7f42b076599d58beeb0b1c73685f80622739)) by @lifescreen-recorder
* feat(installer): implement custom dark theme, modern Segoe UI, DWM dark titlebar, and export developer certificate ([00698ad](https://github.com/lifescreen-recorder/Code/commit/00698ad95fc97c491a0d5e98315a835362ce1f32)) by @lifescreen-recorder
* feat(ci): switch release-bot PR to modern English design, remove instructions, and refine commit diffing ([90b11e7](https://github.com/lifescreen-recorder/Code/commit/90b11e7f14542aec3749c67f99cd2ff4cebaf08d)) by @lifescreen-recorder
* chore(ci): use /tmp for release-bot temporary files and add workflow permission hint ([1941e81](https://github.com/lifescreen-recorder/Code/commit/1941e81eee776ba42142e0e7ae344efc08ab6c95)) by @lifescreen-recorder
* fix(ci): fix yaml syntax indentation in release-bot workflow and use body-path ([99457b7](https://github.com/lifescreen-recorder/Code/commit/99457b7f02f846aebd7fbca07548adf6e1ef67c0)) by @lifescreen-recorder
* feat(installer): stylish branded Inno Setup with cat logo, publisher Baneronetwo (BANSAFAn), and Authenticode signing ([aaa8cfc](https://github.com/lifescreen-recorder/Code/commit/aaa8cfc56eaffc574470446c223250841b6cfccb)) by @lifescreen-recorder
* feat(ci): introduce automated Release Bot with PR changelog and merge-to-release workflow ([815b703](https://github.com/lifescreen-recorder/Code/commit/815b703f1ce8f6f1534291f92f8c7cd29c4e45e5)) by @lifescreen-recorder

# Changelog

All notable changes to **LifeScreen** will be documented in this file.
This project adheres to [Semantic Versioning](https://semver.org/).

## [v0.1.0] - 2026-10-20

### 🚀 Highlights & Features
- Initial public alpha preview release.
- High-performance Zero-Copy GPU Desktop Duplication on Windows (DirectX 11 & DirectX 12).
- Hardware AV1 Next-Gen video encoder auto-prioritization (NVIDIA NVENC, Intel QSV, AMD AMF).
- Windows 11 (24H2) HDR and Wide Color Gamut (WCG) capture support via DXGI 1.5.
- Direct I/O high-throughput NVMe disk writing buffer (256 KB aligned).
- WASAPI Loopback system audio capture with low-latency ring buffer.
- Pure GUI desktop window without background console window.
- Modern Windows Inno Setup installer and portable zip archive.
- Linux and macOS cross-platform capture engine foundation (PipeWire, X11, PulseAudio, ScreenCaptureKit).
