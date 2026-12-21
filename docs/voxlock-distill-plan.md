# VoxLock Distillation Plan for Always-On Low-Power Mic Isolation

## Endgoal

Replace the GPU VoxLock teacher in the always-on APO/VST microphone chain with a **CPU-only distilled VoxLock** (`x7-longcall` or `x11` class) so that:

- no GPU context is ever opened,
- no manual toggle is needed,
- realtime average incremental power stays in the **DeepFilterNet/RNNoise order of magnitude** (~1–2 W CPU incremental, no 13 W+ GPU floor),
- target-speaker isolation quality on shared-bedroom recordings remains close to teacher VoxLock,
- the result loads in the existing Windows / Equalizer APO-compatible **VST2** path.

Fallback only if existing distilled models fail quality or power gates: custom fine-tune/distillation using VoxLock + Yami recipes.

## Scope

### In scope

- Evaluate existing Apache-2.0 distilled VoxLock checkpoints on this machine and Windows:
  - `YamiSukkehirho/voxlock-distill`: `x7-longcall-fd64x4-h256`, `x7-fd64x4-h256`, `x11-fd48x3-h256`, `x5-fd64x4-h128`.
  - `Hansda/VoxLock-SVD-7.49M` as a reference/fallback.
  - `nope-e/voxlock-vst` as a working CPU-ONNX plugin reference.
- CPU-only ONNX Runtime streaming first; no GPU CubeCL port of the student initially.
- Realtime correctness, latency, missed-deadline and power measurements with `C:\Tools\sensors.ps1`.
- Quality comparison against teacher VoxLock and DeepFilterNet on the user's recordings, including target dropouts, background-speaker leak, and high-frequency loss.
- Plugin integration spike toward our Windows VST2/APO path (resampling 48k↔16k, enrollment profile, async inference thread, optional air_mask for >7.35 kHz).

### Out of scope initially

- Training a model from scratch.
- GPU kernel implementation for the distilled model (CPU is the point for always-on power).
- Mobile/browser/Android inference.
- Rewriting the DeepFilterNet core denoiser; it remains the always-on fallback/reference.
- Official APO 1.4.2 VST3 support (it wants VST2; VST3/CLAP is only a reference via `nope-e/voxlock-vst`).

## Goals and Gates

| Gate | Metric | Target |
|---|---|---|
| **G1 latency/throughput** | RTF, single CPU thread, 20/40/80 ms packets; missed deadlines | Average RTF ≤0.25 at 20 ms, ≤0.15 at 80 ms; no missed realtime deadlines in a 15 min replay |
| **G2 power** | LHM CPU package delta, GPU unused; energy per 30 s clip | **≤~2 W incremental realtime average**, ≤~25 J per 30 s clip, **zero GPU context/draw**; no CUDA/ONNX GPU provider loaded |
| **G3 quality** | WER/leak per minute on model-card benchmark plus listening on user's recordings | x7-longcall target: WER ~5%, leak ~1/min or better on user's cases; acceptable target phrase retention; x11 allowed only with explicit quality tradeoff |
| **G4 integration** | APO/VST2 load, enrollment, 48k↔16k resampling, async audio thread | Realtime without underruns at realistic buffers; latency comparable to `nope-e` (~65–100 ms at 48 kHz) or better; no manual toggle |
| **G5 audit** | Independent reproduction of power/latency/quality; license/checksum checks | Pass before accepting as final path |

## Baseline References

Already measured:

- **DeepFilterNet VST core:** ~12 J per 30 s, ~0.4 W average incremental, ~6.5% one core, no GPU.
- **VoxLock teacher GPU:** ~80 J GPU + CPU per 30 s, plus 13 W GPU idle floor if context is held.
- **RNNoise:** estimated ~1–4 J per 30 s, no GPU.

Reference model-card numbers (`YamiSukkehirho/voxlock-distill`, Apple M4 Pro, one CPU thread, ONNX Runtime 1.31.1):

| Variant | Width × blocks | Hop | Chunk + enroll | WER % | Leak/min | RTF @20 ms | Speed-up |
|---|---:|---:|---:|---:|---:|---:|---:|
| VoxLock int8 baseline | 128 × 6 | 128 | 56.6 + 21.0 MB | 5.10 | 0.18 | 0.521 | 1× |
| x5-fd64x4-h128 | 64 × 4 | 128 | 7.6–15.8 + 8.7 MB | 5.12–5.33 | 1.2–2.0 | 0.109–0.141 | 3.7–4.8× |
| x7-fd64x4-h256 | 64 × 4 | 256 | 7.6–15.8 + 8.7 MB | 5.14–5.37 | 1.4–2.2 | 0.070–0.089 | 5.9–7.4× |
| x7-longcall | 64 × 4 | 256 | 11.0 + 8.7 MB | 4.94–5.03 | 0.98 | = x7 | ~7× |
| x11-fd48x3-h256 | 48 × 3 | 256 | 6.7 + 8.2 MB | 6.48 | 6.85 | 0.048 | ~10.9× |
| x21-fd24x2-h256 | 24 × 2 | 256 | 3.3–4.4 + 7.4 MB | 14.3–14.6 | ~36 | 0.025–0.029 | 18–21× |

Reference model-card notes:

- `x7-longcall` is the recommended quality-first default: VoxLock-level WER, lower background leak than plain x7, same speed.
- `x11` is the faster/lower-power option with a WER/leak tradeoff still far better than DeepFilterNet3 (13.30% WER / 22.77 leak/min).
- `x21` is too degraded for isolation.
- Hop 256 uses 16 ms frames (16 ms algorithmic latency vs 24 ms) and requires `voxlock_core_hop256.patch`; x5 hop-128 works with stock `voxlock`/sherpa-onnx.
- Students leak more background words than the teacher (`x7-longcall` ~0.98/min vs teacher ~0.18/min).
- `Hansda/VoxLock-SVD-7.49M`: 7.49M parameters, blocks 1/3/6 retained, SVD + distillation; INT8 ONNX 9.34 MB total, FP16 17.54 MB, FP32 34.78 MB; English overlap SI-SDR 9.33 dB vs teacher 11.14 dB; Ryzen 5 7600 single-thread p95 9.0 ms per 20 ms packet (missed 1/960 deadlines).
- `nope-e/voxlock-vst`: Rust `nih-plug` VST3/CLAP reference, MIT code + Apache-2.0 models, uses distilled VoxLock `chunk_q8_mlp.onnx` + `enroll.onnx` + a 250k-parameter `air_mask.onnx` GRU for 7.35–24 kHz air restoration; ~97 ms async / ~65 ms sync latency at 48 kHz.
- `gpuprog/trafit-voxlock-fast`: same 27M weights/math, removes transposes; CPU x86 VNNI ORT 4-thread RTF 0.12–0.13 → 0.08; no size/quality change.

## Steps

### P0 — Baseline and reproducible harness

1. Freeze current baselines and record commands:
   - DeepFilterNet probe (`rust/deepfilter_runtime_bridge/target/release/probe`) CPU package energy via `C:\Tools\sensors.ps1`.
   - Our VoxLock teacher GPU CLI (`/tmp/voxlock_rows8`) RTF and `nvidia-smi` draw.
   - Host-load note: the `mossgen` session contaminates absolute CPU package power; use paired before/during/after medians and repeat under clean host when possible.
2. Build a small benchmark harness for CPU ONNX candidates:
   - Input: `/tmp/vx_30s.wav`, enrollment `/tmp/vx_enroll.wav`, plus held-out clips from candidate repos.
   - Run at 20/40/80 ms packet sizes, 1 thread (then 2/4 threads), warm-up excluded.
   - Record RTF p50/p95/max, missed deadlines, model load time, RSS, waveform hash/checksum.
3. Download candidate model files and verify SHA256/license:
   - `x7-longcall`, `x11`, `x5` (hop-128 stock path), enrollment fp16/q8 variants, config/HOP files.
   - Apply `voxlock_core_hop256.patch` in a temp copy for hop-256 models; keep stock `voxlock` untouched.
   - Keep experiments under `/tmp` / `C:\Tools`; no repo edits yet.

### P1 — Candidate CPU evaluation

For each candidate (`teacher int8`, `x7-longcall`, `x7`, `x11`, `x5`, optionally `SVD-7.49M`):

1. Run CPU-only ONNX Runtime streaming on the 30 s clip.
2. Measure RTF/deadlines and CPU package power with `sensors.ps1`; compute J per 30 s and realtime average watts. Confirm no GPU process/provider is used.
3. Compare output against teacher waveform and model-card reference clips:
   - cosine/relative error or SI-SDR where clean references exist,
   - listening on user's recordings for target retention, other-voice leakage, pauses, clicks/dropouts,
   - high-frequency brightness (16 kHz base = 7.35 kHz; evaluate whether `air_mask` is needed).
4. Decision:
   - **Pick x7-longcall** if quality is close to teacher and power ≤2 W / ≤25 J.
   - **Pick x11** if x7 power/latency is not low enough and WER ~6.5 / leak ~6.9 is acceptable on user's audio.
   - **Fall back to nope-e model choice or SVD-7.49M** if x7-class output leaks too much.
   - Reject CPU path only if gates fail; do not default back to GPU unless no candidate passes.

### P2 — Plugin integration spike

1. Inspect `nope-e/voxlock-vst` engine details: ONNX Runtime loading, enrollment storage, async ring buffer, 48k/16k resampler, `air_mask`, latency accounting.
2. Choose integration route:
   - **Preferred:** port CPU-ONNX distilled stream into our Windows VST2/APO plugin wrapper (reuse `DeepFilterNetVST` build/CMake and APO VST2 deployment), since official Equalizer APO 1.4.2 loads VST2.
   - **Reference/secondary:** build/fork `nope-e/voxlock-vst` VST3/CLAP for DAW testing, but not the APO target unless using a VST3-capable APO fork.
3. Implement prototype:
   - enrollment WAV/profile file loaded once,
   - 48k↔16k streaming resample,
   - CPU worker thread with fixed packet size and stateful `Stream`,
   - output back to 48k (or 16k + air restoration if needed),
   - bypass-safe startup and no GPU code path.
4. Gate G4: measure latency, CPU utilization, underruns, power in realtime-paced feed; test APO config load.

### P3 — Optional custom distillation/fine-tune

Only if P1/P2 quality gates fail:

1. Build training mixture set matching the user's room: LibriSpeech/AMI/DEMAND plus synthetic mixtures from own recordings (other voices, shared bedroom, low mic gain, hum).
2. Start from `x7-longcall` checkpoint/config and fine-tune with `Yami` distillation/fine-tune code (`code/kit/distill`, `code/longrun`) or VoxLock `train/` + WeSep.
3. Distill from teacher VoxLock outputs with streaming state carried; evaluate held-out shared-bedroom clips and leak/metrics.
4. Export ONNX/int8 and repeat G1–G4; GTX 1070 8 GB may be enough for small student fine-tune, not full teacher training from scratch.

### P4 — Audit, docs, ship

1. Independent audit lane: reproduce power/latency/quality from clean artifacts, verify model licenses/NOTICE/checksums, check no GPU dependency/context.
2. Record results in a probe/decision log alongside the code; commit each phase.
3. Final artifact: APO/VST2 package + model files + enrollment flow + documented power/latency measurements.

## Deliverables

- This plan and a decision log with per-model RTF, power and quality results.
- Adapted model files and benchmark harness script (temp first, then committed where appropriate).
- Working CPU-only VST2/APO prototype if G1–G4 pass.
- Audit report and fallback decision if custom distillation is needed.

## Main Risks and Decision Points

- **Community distilled models are new/self-reported:** validate checksums, licenses, and actual output on user's recordings; do not trust WER/leak tables blindly.
- **Leakage increases as model shrinks:** x7-longcall leak ~1/min is still far better than DFN3 (~22/min); x11 leaks ~6.9/min; listening test decides.
- **Hop 256 patch:** required for x7/x11; changes latency/latency accounting; x5 hop-128 is stock-compatible if patch/integration risk dominates.
- **16 kHz bandwidth:** distilled VoxLock still stops around 7.35 kHz; air_mask/high-frequency restoration adds small CPU cost and needs validation.
- **APO VST2 vs nih-plug VST3:** official APO 1.4.2 loads VST2; plan for VST2 even if VST3 reference works first.
- **Shared-host power noise:** `mossgen` currently adds ~120 W CPU baseline; repeat measurements under clean baseline and report paired deltas.

## Next Single Action

Start P0/P1: download `x7-longcall` and `x11` CPU ONNX artifacts, set up the temp harness, and run the 30 s clip at 20/40/80 ms packets with `C:\Tools\sensors.ps1` for RTF, missed deadlines, and CPU-package joules; keep the GPU teacher path only as the reference/loser unless the distilled CPU path misses G1–G3.
