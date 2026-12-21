# VoxLock Distillation — P2 Integration Notes

Date: 2026-12-21
Reference inspected: `nope-e/voxlock-vst` (`/tmp/voxlock-vst-ref`, shallow clone).

## Reference plugin facts

- `nope-e/voxlock-vst` is a Rust `nih-plug` **VST3 / CLAP** plugin; it does not provide VST2.
- It already ships and loads exactly our chosen **x7-longcall** assets:
  - `Models/chunk_q8_mlp.onnx` = SHA256 `87bf46400b83ef25433bd014753e978e8e24d5327cfd92c9d760267af6b8514a`
  - `Models/enroll.onnx` = SHA256 `88b7ed5f9d85a525dfb22f439d31421cc36e9e0a72074f8a07671bb22814ca77`
  - `Models/air_mask.onnx` = 925 KB 2-layer causal GRU for 7.35–24 kHz air restoration (optional; falls back to rule gating without it).
- Runtime: Rust `ort` 2.0.0-rc.10 with `load-dynamic`, `api-20`, dynamic `onnxruntime.dll`; one intra/inter-op thread.
- Streaming constants: `NFFT=512`, `HOP_16K=256`, `FRAMES_PER_INFERENCE=2` (32 ms/call), `STEP_16K=512`, `DECIM_FACTOR=3` (16k↔48k split resampler), `STEP_48K=1536`, `HOP_48K=768`.
- Latency constants @48 kHz: `BASE_LATENCY_48K_SYNC = STEP_48K + HOP_48K + FIR_HALF + FIR_HALF + AIR_HOP = 3132` samples (~65.2 ms); async adds `STEP_48K` = 4668 samples (~97.2 ms). Matches README (~65/97 ms).
- Architecture: ONNX chunk runner holds LSTM `h/c` state; enrollment runs `enroll.onnx` once and caches `enroll_n/k/v` + warm-start `h/c`; async worker thread uses bounded SPSC ring queues (`rtrb`) with a second worker output queue; offline render forces Sync; bypass skips inference.
- High-frequency restoration is a separate ONNX session (`air_mask.onnx`) using an ERB 24-band 7.35–24 kHz mask driven by the 16 kHz extraction and original 48 kHz spectrum.

## Our plugin wrapper facts

- `DeepFilterNetVst` is a JUCE **VST / VST3** plugin (`FORMATS VST VST3`) using `Corrosion` + `deepfilter_runtime_bridge` (Rust) for the DeepFilterNet engine; APO deployment is the VST2 DLL path.
- `PluginProcessor` owns `DenoiseEngine`, reports latency via `setLatencySamples`, uses APVTS parameters, localisation JSON, and existing VST2 build/deploy/version plumbing.
- Current VST2 skeleton is reusable for a new CPU-only engine; no ONNX Runtime dependency exists yet.

## Chosen route

**Preferred: integrate a CPU-only VoxLock engine into the existing C++ JUCE VST2 wrapper**, using ONNX Runtime C API (`onnxruntime.dll` loaded dynamically, pinned version compatible with nope-e's API 20 / ORT 1.20+). Reuse the x7-longcall `q8-mlp` model, the `nope-e` resampler/step/state design, and add:

1. `VoxLockEngine` C++ class implementing 48k↔16k 3:1 linear-phase split, 32 ms inference steps, enrollment state, sync/async worker option, and 3132/4668 sample latency reporting.
2. Enrollment import (WAV/file or recorded reference) and APVTS/profile persistence; reuse localisation/editor patterns.
3. `air_mask.onnx` high-frequency path after the core stream works (port `air.rs`/ERB filterbank or call ONNX Forge? keep it simple first; validate 16 kHz band-limited output first, then add air to avoid dullness).
4. Build model assets + `onnxruntime.dll` beside the VST2 DLL or under `%LOCALAPPDATA%\VoxLock`; document APO config.

**Rejected as first path:** building/forking `nope-e/voxlock-vst` as the APO target. It is VST3/CLAP only; adapting nih-plug to VST2 would duplicate what our JUCE VST2 wrapper already provides. Keep it as reference for constants, model assets, and the air-mask/ERB implementation.

## Next single action

The 16 kHz and 48 kHz C++ `VoxLockEngine` gates passed (see `docs/voxlock-cpp-prototype.md`), and `VoxLockRealtime` now wires the 48 kHz async worker into a separate JUCE `VoxLockVst` VST2/VST3 spike (see `docs/voxlock-vst-spike.md`: 5 s roundtrip exact, cosine 1.0, zero underruns/drops). Next: add a Windows CI job to build `VoxLockVst` with ONNX Runtime and load it in APO, then add the high-band/complement + `air_mask` path before judging brightness on recordings.
