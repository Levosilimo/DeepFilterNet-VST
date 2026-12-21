# Reproducible VoxLock gates (repo tooling)

Date: 2026-12-21

These are the gate commands that were previously run from `/tmp`. The source
files now live in `tools/`; build outputs can stay under `/tmp` or `build/`.

Model paths used below are local caches. Model hashes are in
`docs/voxlock-third-party-notices.md`. ONNX Runtime headers/library are
required; set `ORT_INCLUDE` and `ORT_LIB` to their directories.

## Prerequisites

```sh
export ORT_INCLUDE=/path/to/onnxruntime/include
export ORT_LIB=/path/to/onnxruntime/lib
mkdir -p /tmp/voxlock_tools
```

On this machine the cached files were under `/tmp/ort_include`,
`/tmp/ort_lib`, `/tmp/voxlock-vst-ref/Models/air_mask.onnx`, and
`/tmp/voxdistill/x7-longcall` / `x7-longcall_noair`.

## 1. FFT/STFT self-test

```sh
g++ -std=c++17 -O2 -Wall -Wextra -I DeepFilterNetVst -I "$ORT_INCLUDE" \
  tools/voxlock_air_selftest.cpp -o /tmp/voxlock_tools/air_selftest
/tmp/voxlock_tools/air_selftest
```

Expected: `fft_inverse_max_err=1.007e-03 stft_unity_max_err=2.384e-07`
(exit 0; thresholds `1e-2` and `1e-4`).

## 2. AirMaskRunner vs Python reference

```sh
g++ -std=c++17 -O2 -Wall -Wextra -I DeepFilterNetVst -I "$ORT_INCLUDE" \
  tools/voxlock_air_probe.cpp -L"$ORT_LIB" -lonnxruntime \
  -Wl,-rpath,"$ORT_LIB" -o /tmp/voxlock_tools/air_probe

/tmp/voxlock_tools/air_probe /tmp/voxlock-vst-ref/Models/air_mask.onnx \
  3 /tmp/voxlock_tools/air_cpp.f32

python3 tools/voxlock_air_ref.py /tmp/voxlock-vst-ref/Models/air_mask.onnx \
  --steps 3 --compare /tmp/voxlock_tools/air_cpp.f32
```

Expected reference: `cosine=0.9999979 rel_l2=2.121e-03`
(`maxdiff=2.306e-04`, `PASS`; exit 1 if cosine < 0.9999 or rel > 0.02).

## 3. Offline engine build/probe

`tools/voxlock_probe.cpp` + `DeepFilterNetVst/VoxLockEngine.cpp` produce the
offline 16 kHz / 48 kHz engine probe:

```sh
g++ -std=c++17 -O2 -Wall -Wextra -I DeepFilterNetVst -I "$ORT_INCLUDE" \
  tools/voxlock_probe.cpp DeepFilterNetVst/VoxLockEngine.cpp \
  -L"$ORT_LIB" -lonnxruntime -Wl,-rpath,"$ORT_LIB" \
  -o /tmp/voxlock_tools/voxlock_offline

/tmp/voxlock_tools/voxlock_offline --models /tmp/voxdistill/x7-longcall \
  --enroll /tmp/eval_rec2_enroll16.wav --in /tmp/eval_rec2_eval48.wav \
  --out /tmp/voxlock_tools/eval_air_48k.wav
```

Use `x7-longcall_noair` (model dir without `air_mask.onnx`) for the no-AIR
arm. The probe prints `rtf`, `peak`, and `rms`.

## 4. Realtime probe build

`tools/voxlock_realtime_probe.cpp` + `VoxLockRealtime.cpp` +
`VoxLockEngine.cpp` are the realtime callback harness (48 kHz, async worker,
`--block`, `--pace-ms`, `--in-place`, `--left-only-stereo`):

```sh
g++ -std=c++17 -O2 -Wall -Wextra -I DeepFilterNetVst -I "$ORT_INCLUDE" \
  tools/voxlock_realtime_probe.cpp DeepFilterNetVst/VoxLockRealtime.cpp \
  DeepFilterNetVst/VoxLockEngine.cpp -L"$ORT_LIB" -lonnxruntime \
  -Wl,-rpath,"$ORT_LIB" -pthread -o /tmp/voxlock_tools/voxlock_realtime

/tmp/voxlock_tools/voxlock_realtime --models /tmp/voxdistill/x7-longcall \
  --enroll /tmp/eval_enroll_high3s.wav --in /tmp/eval_raw_eval_48k.wav \
  --out /tmp/voxlock_tools/rt_air.wav --block 512 --pace-ms 20 --in-place
```

## 5. 48 kHz AIR objective metrics

`tools/voxlock_eval_metrics.py` computes level/SNR/high-band-share metrics and
high-band/low-band cosine/energy ratios for aligned raw/no-AIR/AIR 48 kHz
WAVs. Default delays match this engine: no-AIR `60`, AIR `828` samples.

```sh
python3 tools/voxlock_eval_metrics.py \
  --raw /tmp/eval_raw_eval_48k.wav \
  --noair /tmp/eval_noair_correct_48k.wav \
  --air /tmp/eval_air_correct_48k.wav
```

Expected gate on clip 1: `high_raw_vs_air.cosine=0.99505`,
`energy_ratio=0.8584`; `low_air_vs_noair.cosine=0.99990`. The script emits
JSON.

## 6. DNSMOS (16 kHz; optional perceptual reference)

Model `sig_bak_ovr.onnx` from
`microsoft/DNS-Challenge` master commit
`785ab12275d5cf9341c5e946b0eee9f8825ece3b`, SHA256
`269fbebdb513aa23cddfbb593542ecc540284a91849ac50516870e1ac78f6edd`.
Resample each 48 kHz arm to 16 kHz mono with ffmpeg, then:

```sh
python3 tools/voxlock_dnsmos_score.py /path/to/sig_bak_ovr.onnx \
  /tmp/eval_raw_eval_16k.wav /tmp/eval_noair_correct_16k.wav \
  /tmp/eval_air_correct_16k.wav
```

Recorded results and interpretation: `docs/voxlock-air-eval.md`.

## 7. Power measurement helper

`tools/voxlock_power_probe.py` drives alternating AIR/no-AIR realtime runs
against `C:\Tools\sensors.ps1` on Windows; it expects the probe and model
directories in `C:\Tools\voxlock_probe_src` (or pass the `--probe-dir` and
`--models-*` arguments):

```sh
python3 tools/voxlock_power_probe.py --probe-dir 'C:\Tools\voxlock_probe_src'
```

Results and the paired CPU-time fallback: `docs/voxlock-air.md`.

## 8. Listening pack

The generated 48 kHz A/B WAVs are at `C:\Tools\VoxLockVst-spike\eval\`
(see `README.txt`); provenance and scores are in `docs/voxlock-air-eval.md`.
