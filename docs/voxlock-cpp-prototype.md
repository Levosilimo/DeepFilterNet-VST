# VoxLock C++ Prototype — 16 kHz Core Gate

Date: 2026-12-21
Source: `DeepFilterNetVst/VoxLockEngine.h`, `DeepFilterNetVst/VoxLockEngine.cpp`, `tools/voxlock_probe.cpp`.

## What is implemented

- Minimal C++17 `dfvst::VoxLockEngine` using the ONNX Runtime C API, CPU execution provider only (no EP appended).
- Loads `enroll.onnx` + `chunk_q8_mlp.onnx` and `HOP` from the model directory.
- Reproduces the Python `voxlock` streaming state machine: HOP=256, NFFT=512, PAD=256 reflect padding, Hann² overlap-add/env with gain `-0.5`, stateful LSTM `h/c`, chunked `frames_per_run=100`, flush tail.
- Minimal WAV reader/writer (mono PCM16 or float32) in `tools/voxlock_probe.cpp`; 16 kHz and 48 kHz input/output.
- Ported the `nope-e` 48 kHz path: 61-tap Blackman-windowed sinc lowpass, 30-sample half-delay split, 3:1 phase-0 decimation to 16 kHz, 512-sample (32 ms) inference steps, 23-entry polyphase FIR 1:3 upsampling, 1536-sample 48 kHz packets.

High-band complement (`high_48k`) and the `air_mask` restoration are not yet emitted by this prototype; the 48 kHz output is the processed 7.35 kHz low band. That is the named loser for this gate (kept for the VST2/air phase) because it would mix a second model and high-band gating into the resampler proof.

## Build and run

Temporary gate dependencies:

- ONNX Runtime C API header from v1.32.0 (`/tmp/ort_include`, onnxruntime_c_api.h + error code + ep header)
- ONNX Runtime shared library from the installed CPU-accessible package (`/tmp/ort_lib/libonnxruntime.so.1.32.0`)

```bash
g++ -std=c++17 -O2 -Wall -Wextra \
  -I DeepFilterNetVst -I /tmp/ort_include \
  tools/voxlock_probe.cpp DeepFilterNetVst/VoxLockEngine.cpp \
  -L/tmp/ort_lib -lonnxruntime -Wl,-rpath,/tmp/ort_lib \
  -o /tmp/voxlock_probe

/tmp/voxlock_probe \
  --models /tmp/voxdistill/x7-longcall \
  --enroll /tmp/vx_enroll.wav \
  --in /tmp/vx_30s.wav \
  --out /tmp/voxdistill/out/x7-longcall_cpp_16k.wav
```

## Gate results

### 16 kHz core

Compared against Python `x7-longcall` reference (`/tmp/voxdistill/out/x7-longcall_40ms.wav`, 30 s clip, 40 ms pushes):

| Model | C++ vs Python cosine | Rel L2 | SNR | Max abs diff | Peak / RMS |
|---|---:|---:|---:|---:|---:|
| x7-longcall | 1.000000 | 6.46e-8 | 143.80 dB | 5.96e-8 | 0.43236 / 0.052204 |
| x11 | 0.99999995 | 6.48e-8 | — | 5.96e-8 | 0.43264 / 0.050426 |

Re-checked after adding the 48 kHz resampler: x7-longcall 16 kHz gate unchanged, cosine 1.000000, rel 6.46e-8, max abs diff 5.96e-8.

### 48 kHz roundtrip

Input `/tmp/vx_30s_48k.wav` (30 s, 48 kHz, soxr-upsampled from `/tmp/vx_30s.wav`), enrollment `/tmp/vx_enroll.wav` (16 kHz). Python reference `/tmp/voxdistill/out/x7-longcall_ref48.wav` used the same 61-tap split/decimate, 512-step x7 pushes, and 23-entry upsampler; fixtures are temporary.

| Pair | Cosine | Rel L2 | SNR | Max abs diff | Peak / RMS |
|---|---:|---:|---:|---:|---:|
| C++ 48k vs Python ref48 | 1.000000 | 7.93e-8 | 142.01 dB | 1.19e-7 | 0.433607 / 0.052174 |

The 48 kHz C++ probe wall was 3.92 s (RTF 0.131) on the loaded host; output length 1,440,000 samples matches input.

No audio callback, JUCE processor, CMake target, or APO deployment was touched.

## Next single action

Wire `VoxLockEngine` into the VST2 processor/audio-callback spike (48 kHz host path, async worker, enrollment state), plus add the missing high-band/complement and `air_mask` path before APO real-use listening; gate first on loopback/offline WAV and then on the existing DeepFilterNet VST2/APO deployment path.
