# QNEOqwyenxen v1.0.0

Adaptive screen/video codec prototype written in **Blood 0.0.25** with an optional `-O3` C fast-path kernel.

## Architecture
- `types.blood` — Adaptive profiles (`UltraLite`, `Balanced`, `HighQuality`, `Lossless`), auto hardware-tier selection, rounding quantizer.
- `format.blood` — 32-byte `QNEO` frame header (`QNEO`, version, frame type `Key/Delta/Skip`, profile, width/height, tile size, payload length, FNV-1a checksum).
- `codec.blood` — PackBits hybrid run/literal entropy coder, temporal delta frames, zero-payload `SkipFrame` detection for static screens, full roundtrip unit tests.
- `native/qneo_fast.c` — Fast BT.709 `BGRA -> Y`, 8-byte word `diff_count`, and PackBits encoder/decoder fast-path.
- `main.blood` — Native `1920x1080` roundtrip benchmark.

## Verified `1920x1080` Single-Thread Benchmark (Intel CPU)
- **BGRA -> Y (BT.709):** `2,073,600 px` in `2.32 ms`
- **Encode (synthetic desktop-like frame):** `2,073,600 B -> 32,402 B` (`63x`) in `3.22 ms`
- **Decode:** `0.83 ms`, **`diff_errors=0`** (100% lossless)
- **Estimated Throughput:** **`~180 FPS`** on 1 CPU thread

## Honest Trade-offs
- **Best for:** Ultra-fast sharp desktop/UI/text/HUD recording, lossless intermediate frames, static screens (`SkipFrame` = 0 payload bytes), and custom Blood engine experiments.
- **Not a replacement for GPU silicon:** For high-motion 3D games and direct playback in YouTube/Discord/VLC, hardware **`QSV` / `NVENC` / `AMF` (H.264 / HEVC / AV1)** remains far more efficient and universally compatible.

## Build & Test
```powershell
$env:BLOOD_CC = "D:\Programms\LLVM\bin\clang.exe"
blood check
blood test
blood build --release -o qneo_bench.exe
.\qneo_bench.exe
```
