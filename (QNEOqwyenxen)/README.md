# QNEOqwyenxen v2.0.0

Adaptive tile-based screen/video codec written in **Blood 0.0.25** with an `-O3` C fast-path kernel.

## Features (v2.0.0)
- **BT.709 `YCbCr 4:2:0` (`I420`) subsampling & reconstruction** (`7.91 MB -> 2.97 MB` before compression).
- **`16x16` Tile-Dirty delta segmentation** — encodes only modified tiles with left-neighbor spatial prediction + PackBits hybrid run/literal coding.
- **Zero-cost `SkipFrame`** — emits just `4 bytes` when 0 tiles changed.
- **`QNEO` frame header (32 B)** with FNV-1a checksum + **`QNEF` v2 multi-frame container header (24 B)**.
- **Adaptive hardware-tier profiles:** `UltraLite`, `Balanced`, `HighQuality`, `Lossless`.

## Verified `1920x1080` LIVE_SCREEN Benchmark (Intel CPU, 1 thread)
- **BGRA -> I420:** `4.97 ms` (`7.91 MB -> 2.97 MB`)
- **I420 -> BGRA:** `8.35 ms` | **Roundtrip PSNR:** **`40.29 dB`**
- **KeyFrame (real desktop):** `452,413 B` (**`18.33x`** vs raw `BGRA`)
- **Static Skip (`dirty=0 tiles`):** **`4 B`** in **`1.20 ms`** (**`~836 FPS`**)
- **15% HUD Delta (`dirty=496 tiles`):** **`38,500 B`** (**`53.9x`**) in **`1.47 ms`** (**`~678 FPS`**) | **`errors=0`**
- **Native tests:** **`7/7 passed`**
- **Output file:** `real_capture_test.qneo` (`38,528 B`)

## Honest Trade-offs
- **Shines on:** Desktop/code/UI/menus/HUD recording, ultra-fast lossless tile deltas, near-zero CPU static frames, and custom Blood pipelines.
- **Not a replacement for GPU silicon:** For heavy full-motion 3D games and direct YouTube/Discord/VLC compatibility, hardware **`Intel QSV` / `NVENC` / `AMD AMF` (H.264 / HEVC / AV1)** remains the best choice.

## Build & Test
```powershell
$env:BLOOD_CC = "D:\Programms\LLVM\bin\clang.exe"
blood check
blood test
blood build --release -o qneo_bench.exe
.\qneo_bench.exe
```
