# VoxLock Distillation Evaluation — Wave 1 (CPU-only ONNX)

Date: 2026-12-21
Host: AMD Ryzen 9 5900X under WSL2 Linux 6.18 (20 vCPUs exposed), ONNX Runtime 1.32 CPUExecutionProvider, 1 thread.
Input: `/tmp/vx_30s.wav` (30.0 s, 16 kHz mono), enrollment `/tmp/vx_enroll.wav` (3.0 s, 16 kHz mono), 40 ms packets unless noted.

## Candidates tested

| Candidate | Model files | Notes |
|---|---|---|
| `x7-longcall-fd64x4-h256` | `chunk_q8_mlp.onnx` 11 MB + `enroll.onnx` 16 MB, HOP=256 | `YamiSukkehirho/voxlock-distill`; hop-256 requires `voxlock_core_hop256.patch` |
| `x11-fd48x3-h256` | `chunk_q8_mlp.onnx` 6.2 MB + `enroll.onnx` 15 MB, HOP=256 | same; faster/lower-power, more background leak in model card |
| `arbazsiddiqui/voxlock` `chunk_int8.onnx` | teacher CPU reference | cached ONNX v2; no GPU provider used |

Downloaded model SHA256:

- `x7-longcall/chunk_q8_mlp.onnx`: `87bf46400b83ef25433bd014753e978e8e24d5327cfd92c9d760267af6b8514a`
- `x7-longcall/enroll.onnx`: `88b7ed5f9d85a525dfb22f439d31421cc36e9e0a72074f8a07671bb22814ca77`
- `x11/chunk_q8_mlp.onnx`: `01cdcec7c63b330243e394a49d89cc7338bd397f12aeb4f8ed4807b5ae988f38`
- `x11/enroll.onnx`: `ae66ff2582a3e3e86defe51a02ec89820a6044aeeb39e8e90b452de96c173c1a`
- Both `HOP`: `256` (`51e8ea280b44e16934d4d611901f3d3afc41789840acdff81942c2f65009cd52`)

Runtime verification: `vl.chunk.get_providers()` returned `['CPUExecutionProvider']` for both students; no CUDA/GPU provider was instantiated.

## Latency / throughput (single thread)

Each row is 3 repeats of a fresh stream on the 30 s clip; RTF = total push+flush time / 30 s; missed = push processing time above packet deadline.

| Model | Packet | RTF mean | Push p50 ms | Push p95 ms | Push max ms | Missed deadlines | Enroll init ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| x7-longcall | 20 ms | 0.1537 | 2.74 | 4.97 | 8.34 | 0 / 1500 | 30.3 |
| x7-longcall | 40 ms | 0.1134 | 4.17 | 6.86 | 11.99 | 0 / 750 | 30.3 |
| x7-longcall | 80 ms | 0.0806 | 5.84 | 9.02 | 10.29 | 0 / 375 | 30.3 |
| x11 | 20 ms | 0.0842 | 1.44 | 2.84 | 4.77 | 0 / 1500 | 24.1 |
| x11 | 40 ms | 0.0625 | 2.28 | 3.90 | 6.23 | 0 / 750 | 24.1 |
| x11 | 80 ms | 0.0436 | 3.14 | 5.15 | 7.12 | 0 / 375 | 24.1 |
| teacher int8 | 40 ms | 0.5019 | — | — | — | — | 43.4 |

Gate G1 target was ≤0.25 RTF at 20 ms and ≤0.15 at 80 ms with zero missed deadlines: **both students pass**. x7-longcall is 4.4× faster than teacher CPU; x11 is 8.0× faster.

## CPU power measurement

Sensor: `powershell.exe -NoProfile -ExecutionPolicy Bypass -File 'C:\Tools\sensors.ps1' -Seconds N -IntervalMs 250` (LibreHardwareMonitor CPU package power). Paired baseline 6 s before and 6 s after, 12 s continuous active streaming loop at 40 ms packets. Host load average ~3.5–5.9 during the clean pairs; the shared `mossgen` workload was active on the host (~120 W package baseline, GPU 31–36% load). GPU rows were similar in baseline/active (no inference GPU use).

| Model | Clips in active loop | Process CPU s/clip | Pre baseline W | Active W | Post baseline W | Delta vs pre/post avg W | Energy J / 30 s | Realtime avg W | RTF e2e |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| x7-longcall | 4 | 3.58 | 123.60 | 128.73 | 121.57 | 6.14 | **22.0** | **0.73** | 0.113 |
| x11 | 7 | 2.01 | 122.07 | 128.72 | 122.50 | 6.44 | **12.9** | **0.43** | 0.063 |

Gate G2 target was ≤~2 W realtime average and ≤~25 J per 30 s clip with no GPU context: **both students pass on this pair**. Values are noisy by shared-host load; the earlier contaminated trial (load ~10, host slowed both models) gave x7 ~50–80 J; repeat under a clean host is desirable before final acceptance. Baseline reference: DeepFilterNet VST core measured ~12 J / 30 s (~0.4 W average incremental); VoxLock GPU teacher ~80 J GPU+CPU / 30 s plus ~13 W GPU idle floor.

## Quality parity on the 30 s clip

Same enrollment, 40 ms packets, students vs teacher CPU int8 output:

| Student | Cosine vs teacher | Relative L2 error | SNR vs teacher | RMS (peak) |
|---|---:|---:|---:|---:|
| x7-longcall | 0.992496 | 0.1237 | 18.15 dB | 0.05220 (0.4324) |
| x11 | 0.983747 | 0.1847 | 14.67 dB | 0.05043 (0.4326) |
| teacher | 1.000000 | — | — | 0.05362 (0.4375) |

Outputs saved for listening at `/tmp/voxdistill/out/{teacher-int8,x7-longcall,x11}_40ms.wav`.

Model-card held-out benchmarks (`YamiSukkehirho/voxlock-distill`):

- `x7-longcall`: WER ~4.94–5.03% (teacher 5.10%), leak ~0.98 words/min (teacher ~0.18), speed ~7×.
- `x11`: WER ~6.48%, leak ~6.85 words/min, speed ~10.9×.
- `x21`: WER 14.3–14.6%, leak ~36/min — rejected as too degraded.

Gate G3: **provisional pass for x7-longcall** (waveform parity + model-card benchmark; local WER/leak/listening on real shared-bedroom recordings still pending user). x11 has a larger quality tradeoff.

## Decision

**Primary: `x7-longcall` with `q8-mlp`, 1 CPU thread.** It passes G1, G2 (~0.73 W / 22 J) and provisional G3, and is far closer to the teacher than x11.
**Low-power fallback: `x11`** (0.43 W / 13 J) if later real-room listening shows x7 is not needed or power must be minimized; its higher leak/min is the loser tradeoff.
**No custom distillation yet** — existing distilled checkpoint is sufficient for the plugin spike. `SVD-7.49M` not needed as first candidate (larger/slower than x7-class, similar teacher-level quality).

## Next action

P2 integration spike: inspect `nope-e/voxlock-vst` CPU-ONNX streaming/plugin architecture and the existing `DeepFilterNetVST` VST2 wrapper, then choose the smallest path to a Windows APO/VST2 prototype using `x7-longcall` `q8-mlp` with no GPU runtime.
