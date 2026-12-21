# VoxLock C++ Prototype — 16 kHz Core Gate

Date: 2026-12-21
Source: `DeepFilterNetVst/VoxLockEngine.h`, `DeepFilterNetVst/VoxLockEngine.cpp`, `tools/voxlock_probe.cpp`.

## What is implemented

- Minimal C++17 `dfvst::VoxLockEngine` using the ONNX Runtime C API, CPU execution provider only (no EP appended).
- Loads `enroll.onnx` + `chunk_q8_mlp.onnx` and `HOP` from the model directory.
- Reproduces the Python `voxlock` streaming state machine: HOP=256, NFFT=512, PAD=256 reflect padding, Hann² overlap-add/env with gain `-0.5`, stateful LSTM `h/c`, chunked `frames_per_run=100`, flush tail.
- Minimal WAV reader/writer (mono PCM16 or float32) in `tools/voxlock_probe.cpp`; 16 kHz input/output only.

The 48 kHz 3:1 split resampler was deliberately left out of this gate (loser choice: it adds DSP variables before the ONNX stream is proven). Port it from `nope-e/voxlock-vst/src/resampler.rs` after this core gate.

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

Compared against Python `x7-longcall` reference (`/tmp/voxdistill/out/x7-longcall_40ms.wav`, 30 s clip, 40 ms pushes):

| Model | C++ vs Python cosine | Rel L2 | SNR | Max abs diff | Peak / RMS |
|---|---:|---:|---:|---:|---:|
| x7-longcall | 1.000000 | 6.46e-8 | 143.80 dB | 5.96e-8 | 0.43236 / 0.052204 |
| x11 | 0.99999995 | 6.48e-8 | — | 5.96e-8 | 0.43264 / 0.050426 |

`frames`, `h/c` flattening, OLA and flush all match Python to float rounding. C++ probe wall was 5.08 s on the loaded host for x7-longcall (RTF 0.169) and 1.43 s for x11 (RTF 0.048); these are probe numbers, not final plugin latency.

No audio callback, JUCE processor, CMake target, or APO deployment was touched.

## Next single action

Port the `nope-e/voxlock-vst` 48 kHz 3:1 linear-phase split resampler into `VoxLockEngine` and gate the 48 kHz WAV roundtrip (16 kHz core stream must stay identical); then wire the engine into a VST2 processor/callback spike.
