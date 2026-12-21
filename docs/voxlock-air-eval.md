# VoxLock AIR perceptual/objective evaluation

Date: 2026-12-21

## Method

Reference-free perceptual score: Microsoft DNSMOS P.835 primary model
`sig_bak_ovr.onnx` (from `microsoft/DNS-Challenge` master commit
`785ab12275d5cf9341c5e946b0eee9f8825ece3b`, SHA256
`269fbebdb513aa23cddfbb593542ecc540284a91849ac50516870e1ac78f6edd`),
16 kHz resampled input, 9.01 s windows with 1 s hop, standard polynomial
mapping to SIG/BAK/OVRL (1–5 scale). The P808 mel model was skipped because
`librosa` is absent in the local environment; that is the named loser for
this evaluation. DNSMOS runs at 16 kHz, so it **cannot hear the 7.35–24 kHz
AIR band**; high-band restoration is measured separately on 48 kHz signals.

Engines: `tools/voxlock_probe` / C++ `VoxLockEngine`, x7-longcall distilled
student, CPU ONNX Runtime 1.32; AIR model pinned in `docs/voxlock-air.md`.
Input and output alignment for comparison: raw delay 0, no-AIR engine delay
60 samples, AIR engine delay 828 samples (verified earlier with impulse and
low-band correlation).

Evaluation clips (each uses a 3 s enrollment from the same target speaker and
excludes that enrollment segment from the scored portion):

1. `with_no_apo_config__first_lowvolume_then_highvolume_on_audiointerface_lev.mp3`,
   high-gain section 49–72 s; enrollment 49–52 s, scored 52–72 s (19.98 s).
2. `Recording_20261219_214700.mp3`, 22.7 s; enrollment 2–5 s, scored
   5–22.7 s (17.7 s).
3. `with_current_apo_config_lev.mp3`, existing RNNoise/T-De-Esser/RoughRider/
   LoudMax APO output (33.7 s) — a reference chain output, not a same-raw
   A/B.

Enrollment mismatch note: using the fixed test clip `/tmp/vx_enroll.wav`
(which does not match the speaker in clip 1) attenuated clip 1 output to
RMS 0.00215 vs raw 0.0328 and gave DNSMOS OVRL 1.95, so it was rejected as a
speaker-mismatch artifact; all results below use same-recording enrollment.

## DNSMOS (mapped 1–5; `raw` outputs and mapped in parentheses where useful)

| Clip / arm | SIG | BAK | OVRL | Raw model vector |
|---|---:|---:|---:|---|
| Clip 1 raw | 3.405 | 4.126 | 3.163 | 3.754 / 4.380 / 3.565 |
| Clip 1 no-AIR | **3.474** | **4.157** | **3.238** | 3.873 / 4.450 / 3.685 |
| Clip 1 AIR | 3.405 | 4.101 | 3.153 | 3.755 / 4.325 / 3.550 |
| Clip 2 raw | 3.499 | 4.072 | 3.247 | 3.917 / 4.266 / 3.700 |
| Clip 2 no-AIR | 3.502 | **4.147** | **3.289** | 3.923 / 4.426 / 3.770 |
| Clip 2 AIR | 3.473 | 4.129 | 3.245 | 3.872 / 4.385 / 3.697 |
| Current RNNoise chain clip 3 | 3.431 | 4.081 | 3.187 | 3.799 / 4.284 / 3.603 |

## 48 kHz spectral / level metrics (scored sections)

| Clip / arm | RMS | Peak | Active speech RMS | Floor | SNR dB | High >7.35 kHz share | High cos vs raw | High energy ratio | Low cos vs no-AIR |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Clip 1 raw | 0.0331 | 0.292 | 0.0314 | 3.01e-5 | 60.4 | 0.00511 | 1.0 | 1.0 | — |
| Clip 1 no-AIR | 0.0350 | 0.313 | 0.0324 | 1.31e-5 | 67.9 | 2.0e-5 | — | — | 1.0 |
| Clip 1 AIR | 0.0351 | 0.313 | 0.0334 | 1.31e-5 | 68.1 | 0.00391 | **0.995** | **0.858** (-0.66 dB) | 0.9999 |
| Clip 2 raw | 0.0792 | 0.976 | 0.0637 | 2.31e-4 | 48.8 | 1.8e-4 | 1.0 | 1.0 | — |
| Clip 2 no-AIR | 0.0846 | 1.059 | 0.0683 | 8.6e-6 | 78.0 | 0.0 | — | — | 1.0 |
| Clip 2 AIR | 0.0847 | 1.036 | 0.0682 | 8.6e-6 | 78.0 | 1.2e-4 | **0.9845** | **0.741** (-1.30 dB) | 1.0 |
| RNNoise chain | 0.0424 | 0.572 | 0.0434 | 0 (23.2% zero) | — | 0.00514 | — | — | — |

`cos` and `energy ratio` are high-pass (>7.35 kHz) AIR output vs raw input,
after alignment; low cos is low-pass AIR vs no-AIR.

## Verdict

- AIR restores **74–86%** of the raw high-band energy (correlation 0.985–0.995
  with the raw high band) while leaving the low band effectively untouched
  (cos ≥ 0.9999 vs no-AIR). No-AIR output is band-limited to 7.35 kHz.
- DNSMOS at 16 kHz is nearly unchanged by AIR: AIR − no-AIR is −0.04 to −0.09
  OVRL (slightly lower SIG/BAK), while AIR vs raw is 0.00 to −0.01 OVRL. This
  is expected because DNSMOS cannot observe the restored 7.35–24 kHz band;
  it does show no large low/mid-band regression.
- Relative to the current RNNoise-chain output (different recording), AIR
  VoxLock scores 3.15–3.25 OVRL vs 3.19 for the RNNoise chain; no-AIR scores
  3.24–3.29 OVRL; the differences are within the small-scale range of a
  single DNSMOS run. VoxLock preserves near-raw level and active speech
  dynamics, while the current chain is louder/RMS 0.042 and has 23% exact-zero
  sample gating.
- Remaining limitation: this is objective/no-reference scoring, not a human
  listening panel; AIR's audible >7.35 kHz benefit is supported by the
  high-band correlation/energy metrics, not by DNSMOS.

## Listening pack

Same-recording 48 kHz mono WAV A/B pack for listening is staged at
`C:\Tools\VoxLockVst-spike\eval\`:

- `clip1/clip1_raw.wav`, `clip1_voxlock_noair.wav`, `clip1_voxlock_air.wav`
  (19.976 s; delays trimmed to align onset).
- `clip2/clip2_raw.wav`, `clip2_voxlock_noair.wav`, `clip2_voxlock_air.wav`
  (17.700 s; delays trimmed to align onset).
- `clip3/clip3_rnnoise_chain_existing.wav` (33.696 s; existing RNNoise APO
  chain output, a different recording).
- `README.txt` with the same provenance and metric summary.

## Reproduce

- Models: `/tmp/voxdistill/x7-longcall` (AIR) and `x7-longcall_noair` (no
  `air_mask.onnx`).
- Engine binary: build from `tools/voxlock_probe.cpp` +
  `DeepFilterNetVst/VoxLockEngine.cpp` (commands in
  `docs/voxlock-reproducible-gates.md`).
- Objective metrics: `tools/voxlock_eval_metrics.py`.
- DNSMOS scoring: `tools/voxlock_dnsmos_score.py` with
  `sig_bak_ovr.onnx` (SHA256 in `docs/voxlock-third-party-notices.md`);
  inputs resampled to 16 kHz with ffmpeg.
- All gate commands: `docs/voxlock-reproducible-gates.md`.
