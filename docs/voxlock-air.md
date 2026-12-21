# VoxLock air_mask high-band restoration

Date: 2026-12-21

## Result

`VoxLockEngine` now loads optional `<model dir>/air_mask.onnx` alongside
`enroll.onnx` and `chunk_q8_mlp.onnx` and restores 7.35–24 kHz on the 48 kHz
output. If `air_mask.onnx` is absent, the engine keeps the previous low-band
only path and its 4608 prefill.

The port follows `nope-e/voxlock-vst` (`src/air.rs`, `src/engine.rs`):
24-band low ERB schedule (60–7350 Hz, norm off), 24-band high analysis
(7350–24 kHz, norm off), 24-band high synthesis (7350–24 kHz, norm-per-bin on),
a 1536-point FFT / 768-hop STFT with symmetric Hann analysis+synthesis and
Hann-squared overlap-add, a 2-layer 128-hidden causal GRU (`feats` 96 inputs,
`h` state, 24 high-band mask outputs), and the transition-band rule below
7.35 kHz. The engine's 3:1 48k→16k lowpass/decimator and 1:3 polyphase
upsampler remain unchanged; the 48 kHz low-band TSE stream, low-band mix
(before its high band is removed), and the removed high band are aligned into
the air STFT history (hop-30 frames for speech extractor and high band),
so the air model sees aligned 48 kHz frames.

- Model: `nope-e/voxlock-vst` `Models/air_mask.onnx` at commit
  `358576280c2b324fa530babf7cc0ce70087b7f9f`, MIT license; SHA256
  `d6791b245c23cffcbe557f6d698ce32414d336d8774b63b57d54797d440fc501`.
- Files: `DeepFilterNetVst/VoxLockAir.h` (FFT, ERB filterbank, STFT/ISTFT,
  `AirMaskRunner`); `VoxLockEngine.h/.cpp` (model load, low+high mix, flush
  drain); `VoxLockRealtime.h/.cpp` (prefill/latency selection).
- CI: the Windows `VoxLockVst` job downloads the pinned `air_mask.onnx`,
  verifies SHA256, and packages it in `Models/` under VST, VST3 and the staged
  root.

## Verifying gates (all measured on this host)

Reproducible commands and expected values are in
`docs/voxlock-reproducible-gates.md`; the gate scripts are in `tools/`.

1. **FFT/STFT reconstruction** (`/tmp/air_stft_test.cpp`, 6 steps, 512-sample
   and 123-sample impulses): inverse FFT max error `1.007e-3` (float FFT),
   STFT unity-mask overlap-add max error `2.384e-7` over all output samples.
2. **Air runner vs Python reference** (same `air_mask.onnx`, deterministic
   1200 Hz low + 10.5/16 kHz high input, 3 steps = 4608 samples, CPU ORT
   1.32): cosine **0.999998**, relative L2 **2.121e-3**, max abs diff
   **2.306e-4**. Remaining difference is float-FFT/feature accumulation order,
   not graph wiring.
3. **End-to-end high-band restoration** (`/tmp/vx_2s_high.wav` = 2 s 48 kHz
   speech mix + 10.5/16 kHz tones; x7-longcall, same enrollment):
   - no-air: high >7350 Hz energy **2.77**, high/low **1.76e-7**;
   - with air: high >7350 Hz energy **2,382,799**, high/low **0.152**,
     peak **0.460608**, finite.
   - High-pass component of output aligns to input at lag **828 samples**
     (60-sample split FIR + 768-sample air frame hop); lowpass component after
     prefill aligns to the previous low-band output at **0.999872** cosine.
4. **Realtime/offline exactness with air** (2 s 48 kHz, 512-sample callback
   blocks, 20 ms pace, in-place host buffers): Windows probe output
   `out48_air_win.wav` has 99,840 samples (96,000 + 3,840 prefill),
   queued=62, dropped=0, underrun=0, worker_errors=0; after removing the
   3840-sample prefill it equals the offline engine WAV with **maxdiff 0.0**.
   Windows vs Linux output maxdiff **3.35e-8** (cosine 0.99999994).
5. **APO benchmark**: `C:\Tools\apo-bench\Benchmark.exe` with temporary
   `Device: Benchmark / HP: 110 Hz / VSTPlugin: Library VoxLock\VoxLock.dll`
   loaded the configuration in **268.9 ms** and processed 96,000 frames with
   no crash/error; output is zeros because the async worker is not paced in
   Benchmark's tight loop (same expected behavior as the previous build). The
   live config was restored byte-identically (SHA256
   `60785ab0c8a0478072443999ff62d85d68e25d2ecc22e74f7df8d9c7ad7374d0`).
6. **Live Equalizer APO 1.4.2 capture with AIR** (4 s room noise each, 48 kHz
   mono, `Device: Host Microphone + Aux Focusrite USB Audio {5e04...}` in
   `config.txt`, captured via Windows ffmpeg dshow): raw mic RMS **6.619e-4**,
   50 ms median **6.508e-4**, peak **2.991e-3**, high/full energy **0.00351**,
   exact-zero **1.85%**; APO VoxLock AIR RMS **1.039e-4** (-16.1 dB),
   50 ms median **8.014e-5**, peak **9.155e-4**, high/full **0.01213**
   (3.46× higher high-band share), exact-zero **15.42%**. `config.txt` was
   restored byte-identically (SHA256 `60785ab0...d7374d0`).
7. **Windows CI artifact** latest run `50811210373` (head `cddc7b2`, both
   `build-voxlock-vst` and `build-and-package` green):
   `VoxLockVst-spike-windows.zip` SHA256
   `6cbe16dee79e202ad5eefd2f81172b5c08dad267b0a2510f47090f66d10ea462`;
   `VST/VoxLock.dll` SHA256
   `72ec23321b4e3adb404713151dd1e7635c97bc040318b49ab7edab564dc42791`;
   the job verifies all model SHA256 values and packages `licenses/` plus
   `voxlock-third-party-notices.md`; refreshed into
   `C:\Tools\VoxLockVst-spike\VST\`. The APO plugin folder keeps the earlier
   AIR DLL (`7bf12046...bf45b`, same AIR source, locked while the APO audio
   service has it loaded) and received the updated licenses/notices.
   The earlier AIR-only run `50799040108` artifact had zip SHA
   `bbe62c53a2d3a0e040660c9c9073c9e8df209e2336d04544be5ad01944bd1a0f` and DLL
   `7bf12046e1cf163edd8fb10d0cf829dde765e41aa32bea67b3c2eabe3ecbf45b`.
   `DeepFilterNetVst/CMakeLists.txt` was bumped to `2026.12.21.1`; the
   `build-and-package` release job now skips publishing when a release tag
   already exists on another commit instead of failing, so non-release
   commits keep CI green. The published release
   `DeepFilterNet-v2026.12.21.1-windows.zip` (31,675,544 bytes) is the new
   DeepFilterNet release.

## Latency and prefill

- Engine algorithmic delay with air: **828 samples** (60 split FIR + 768 air
  frame hop).
- Wrapper reported latency: **4668 samples** (~97.25 ms at 48 kHz), matching
  the previous effective total; prefill is now selected at prepare time:
  **3840** samples when `air_mask.onnx` is loaded, **4608** when it is absent.
  Both paths therefore place the first non-zero output at absolute sample
  **4613** for the 2 s test input.
- `reset()` resets both the TSE state and the air GRU/STFT history.
- If `air_mask.onnx` fails to load, the engine keeps running low-band-only and
  exposes the load error via `VoxLockEngine::airError()` / `airReady()`.

## CPU power measurement (AIR vs no-AIR)

Host at measurement time: Ryzen 5900X, load average moved from 9.3 to 0.4;
`C:\Tools\sensors.ps1` (LibreHardwareMonitor CPU package power, 250 ms
samples). The host was heavily loaded during the first attempt and moderately
loaded during the second, so single-run absolute power deltas are noisy at the
±2 W sensor/drift level.

Realtime-paced 30 s clip, `block=1536`, `pace=20 ms` (probe wall
29.34–29.38 s, queued=937, dropped=0, underrun=0, worker_errors=0, output tails
3840 AIR / 4608 no-AIR):

| Run | Output | Probe wall (s) | Active avg W | Avg-base delta | Integrated avg over clip |
|---|---|---:|---:|---:|---:|
| air1 | 3840 tail | 29.384 | 105.8 | +1.73 | 1.63 W |
| noair1 | 4608 tail | 29.385 | 101.7 | +1.19 | 1.13 W |
| noair2 | 4608 tail | 29.325 | 99.8 | +1.66 | 1.58 W |
| air2 | 3840 tail | 29.341 | 99.6 | -1.92 | -1.83 W |

Baselines drifted from ~105 W to ~98 W across the four runs and one-core
package resolution is only ~2 W, so these sensor runs cannot resolve the AIR
incremental delta by themselves; absolute estimates are also noise-limited.

Paired CPU-time measurement removes the host drift (Linux offline engine, same
30 s input, output to `/dev/null`, three alternating AIR/no-AIR pairs):

| Pair | AIR CPU-s | no-AIR CPU-s | AIR delta |
|---|---:|---:|---:|
| 1 | 4.04 | 3.35 | 0.69 s |
| 2 | 4.32 | 3.47 | 0.85 s |
| 3 | 3.82 | 3.33 | 0.49 s |
| mean | 4.06 | 3.38 | **0.677 s / 30 s clip** |

A `yes` one-core busy calibration with `sensors.ps1` at quiet host (load ~0.4)
raised CPU package power from ~98–99 W idle to ~100 W (+1.7–2.0 W per full
core-second). Using a conservative **2 W per full core-second**:

- AIR incremental realtime power = `0.677 s / 30 s × 2 W` = **0.045 W**
  (1.35 J per 30 s clip).
- Total engine realtime power ≈ `4.06 s / 30 s × 2 W` = **0.27 W**
  (8.1 J per 30 s clip), vs no-AIR 0.23 W.

Gate G2 is ≤~2 W realtime incremental and ≤~25 J per 30 s clip with no GPU
context: **passes by a wide margin** under this estimate. The AIR overhead
stays below the 2 W gate even if the per-core coefficient were as high as
~88 W; total engine power stays below it at any plausible ≤14 W/core-second.
The earlier Python x7-longcall streaming measurement (~0.73 W / ~22 J per 30 s)
is the more pessimistic absolute reference and also passes.

## Remaining notes / deferrals

- Reference-free DNSMOS and 48 kHz high-band objective scoring on the user's
  recordings is recorded in `docs/voxlock-air-eval.md`; a human listening
  test remains (DNSMOS runs at 16 kHz and cannot hear the restored >7.35 kHz
  band).
- Live APO microphone capture with AIR was verified (see gate 6); the
  `audiodg` service loaded the staged `VoxLock.dll`, `onnxruntime.dll`, and
  `Models/air_mask.onnx` through the restored production config.
- Model assets are fetched by CI from pinned upstream URLs; package
  distribution still needs the upstream license/NOTICE text if shipped
  outside this workspace.
