# VoxLock VST2 Spike — Processor/Audio-Callback Wiring

Date: 2026-12-21

## Files

- `VoxLockVst/PluginProcessor.h/.cpp`: minimal JUCE `AudioProcessor` (`VoxLockVstAudioProcessor`), VST/VST3 target name `VoxLockVst`, product `VoxLock`.
- `VoxLockVst/CMakeLists.txt`: separate CMake project for the spike; reuses `extern/JUCE` and `extern/FST` VST2 compat headers; requires `-DONNXRUNTIME_DIR=<onnxruntime root with include/onnxruntime_c_api.h and lib/onnxruntime.lib+dll>`.
- `DeepFilterNetVst/VoxLockRealtime.h/.cpp`: audio-thread-safe wrapper in front of `VoxLockEngine`.
- `tools/voxlock_realtime_probe.cpp`: headless 48 kHz WAV runner for the realtime wrapper (same model/enrollment inputs as the offline probe).

The existing `DeepFilterNetVst` processor/engine/CMake workflow is untouched.

## Runtime design (spike)

- Host sample rate: 48 kHz only; other rates pass through with latency 0.
- Buses: stereo input/output (same mono/stereo layout rule as `DeepFilterNetVst`); per block the louder channel (by summed energy over the block) is selected as the mono input and the processed mono stream is written to all channels. This keeps APO's mono-mic stereo-silent-channel feed at full level instead of the -6 dB of averaging; stereo sources are collapsed to the louder side.
- Audio callback accumulates host samples into 1536-sample (32 ms) jobs and hands them to a dedicated worker thread via a 16-slot lock-free job ring; worker calls `VoxLockEngine::push48k` with the enrolled 16 kHz voiceprint and appends processed 48 kHz samples to a lock-free output ring.
- Output ring is pre-filled with `kLatencySamples = 3 * 1536 = 4608` zero samples (~96 ms at 48 kHz) during `prepare`, matching the async startup budget and preventing startup underruns/gaps. Reported latency is 4608 samples when ready, 0 when not.
- `processBlock` sanitizes NaN/Inf; if engine is not ready (bad paths/sample rate/load error) it passes audio through unchanged. Host blocks are processed **in place** (`inputs[ch] == outputs[ch]` is the JUCE/VST2 normal case): the wrapper must not clear outputs before reading inputs; the fixed loop reads each input sample, enqueues it into `inAccum`, then writes the output-ring sample. (The initial version cleared outputs first and destroyed its own in-place input; commit `3735511`.)
- Enrollment state: model directory and 16 kHz enrollment WAV are plugin state XML attributes (`modelDir`, `enrollmentWav`); defaults come from `VOXLOCK_MODELS_DIR` / `VOXLOCK_ENROLL_WAV`, else `<module dir>/Models` and `<module dir>/enrollment_16k.wav`. State path changes take effect at the next `prepareToPlay`.
- Worker shutdown avoids blocking in the output-ring backpressure loop when `releaseResources` stops the engine.
- `flushAndDrain` also queues a partial final input block so teardown does not lose the last `<1536` samples.

## Headless gate (compiled and run on Linux/WSL)

Built with the same ORT 1.32 CPU shared library and headers used for `tools/voxlock_probe`:

```bash
g++ -std=c++17 -O2 -Wall -Wextra \
  -I DeepFilterNetVst -I /tmp/ort_include \
  tools/voxlock_realtime_probe.cpp \
  DeepFilterNetVst/VoxLockRealtime.cpp DeepFilterNetVst/VoxLockEngine.cpp \
  -L/tmp/ort_lib -lonnxruntime -Wl,-rpath,/tmp/ort_lib -pthread \
  -o /tmp/voxlock_realtime_probe

/tmp/voxlock_realtime_probe \
  --models /tmp/voxdistill/x7-longcall \
  --enroll /tmp/vx_enroll.wav \
  --in /tmp/vx_5s_48k.wav \
  --out /tmp/voxdistill/out/x7_5s_realtime48.wav \
  --block 512 --pace-ms 5
```

5 s 48 kHz input, 512-sample callback blocks paced at 5 ms (faster than realtime), compare against `/tmp/voxdistill/out/x7_5s_offline48.wav` / `x11_5s_offline48.wav` after removing the 4608-sample latency prefill:

| Model | Output length | Stats | vs offline reference |
|---|---:|---|---|
| x7-longcall | 244608 = 240000 + 4608 prefill | queued=156 dropped=0 underrun=0 worker_errors=0 | cosine **1.0**, rel **0.0**, maxdiff **0.0** over all 240000 samples |
| x11 | 244608 = 240000 + 4608 prefill | queued=156 dropped=0 underrun=0 worker_errors=0 | cosine **1.0000001**, rel **0.0**, maxdiff **0.0** over all 240000 samples |

Worker wall time was ~2.38 s for 5 s of audio under probe pacing (bug fix verified: an initial `workerReady` race dropped the first 512-sample callback earlier; fixed by waiting for worker startup in `prepare`).

Stereo left-only APO-style feed gate (2 s input, channel 0 = speech, channel 1 = silence, `--left-only-stereo 1`, 512 blocks, pace 20 ms): output after 4608 prefill equals mono offline reference with cosine **0.9999999**, rel **0.0**, maxdiff **0.0**; queued=62, dropped=0, underrun=0, worker_errors=0.

In-place probe (same headless runner with `--in-place 1`): x7-longcall 2 s, 512 blocks, pace 20 ms gives cosine **0.9999999**, rel **0.0**, maxdiff **0.0** vs offline, queued=62, dropped=0, underrun=0, worker_errors=0. This exercises the alias path the VST2 host uses.

Not built locally: the JUCE VST2/VST3 target needs initialized `extern/JUCE` + `extern/FST` submodules and a Windows ONNX Runtime root; CI builds it on windows-2022 (below).

## Deliberate deferrals (named losers for this step)

- High-band complement (`high_48k`) and `air_mask.onnx` 7.35–24 kHz restoration: not wired; output is the processed 7.35 kHz low band. This spike's gate is ONNX stream/realtime wiring, not final brightness.
- GUI/enrollment recording: no editor; enrollment is a 16 kHz WAV path in state/env/default directory.
- Host sample rates other than 48 kHz: pass through; resampler for other rates is later.
- Stereo silent-channel mono mic path: fixed by louder-channel block selection (loser: averaging, which lost 6 dB on APO's one-active-channel feed; also rejected per-sample active-channel switching as unstable for true stereo).
- Windows VST2 build/APO load: CI build, VST2 load/process gate, and APO VSTPlugins staging done; live APO service playback pending.

## Windows CI result (run 50789444897, commit `3735511`)

`build-voxlock-vst` job **success** (includes the in-place host input fix; earlier runs: 50786183633 built `383cc8c`, 50784726061 built `b1e5dbb`).

Artifact `VoxLockVst-spike-windows` (downloaded to `/tmp/voxlock_ci` locally, staged to `C:\Tools\VoxLockVst-spike`):

- `VoxLockVst-spike-windows.zip` 88 MB, SHA256 `740b796c0a800e8af060d2564310cf862328b5239767704ebf7b4b4ce3971938`
- `VST/VoxLock.dll` SHA256 `c30c7aa1334c103104de925c554896166177fed311250d4b687f431385cc398c`
- `VST/onnxruntime.dll` SHA256 `348c3d29d6995eee37e3451825eaddb7ea7400be3afda6ca2286b12bc775f042`
- `VoxLockVst-spike-windows.sha256` (matches zip hash)

Contents:

- `VST/VoxLock.dll` (5,178,880 bytes) + `VST/onnxruntime.dll` + `VST/Models/{chunk_q8_mlp.onnx,enroll.onnx,config.yaml,HOP}`
- `VST3/VoxLock.vst3/Contents/x86_64-win/VoxLock.vst3` + `onnxruntime.dll` + `Models/`
- `Models/` at archive root + `voxlock-vst-spike.md`

Windows ONNX Runtime 1.32.0 was downloaded in CI; CMake configured and built VST2 + VST3 on windows-2022. `VoxLock.dll` and the VST3 module are PE32+ x86-64 and the VST2 DLL contains the `VSTPluginMain` export and imports `onnxruntime.dll`.

Windows VST2 load/process gate (actual Windows Python 3.9 ctypes host, scripts `C:\Tools\voxlock_load_smoke.py` and `C:\Tools\voxlock_process_smoke.py`; host callback supplies `audioMasterVersion=2400`, sample rate 48000, block size 512, vendor/product strings, getDirectory):

- `VoxLock.dll` loads via `LoadLibrary`/`WinDLL` and imports `onnxruntime.dll` from the same folder.
- `VSTPluginMain` returns a valid `AEffect` (magic `0x56737450`, 2 inputs / 2 outputs, `effGetEffectName` = `VoxLock`); `effSetSampleRate`/`effSetBlockSize`/`effMainsChanged` return 0.
- 2 s 48 kHz mono speech (left active, right silent, 512-sample blocks paced at realtime, `processReplacing`) with `VOXLOCK_MODELS_DIR`/`VOXLOCK_ENROLL_WAV` pointed at `VST\Models` and `VST\enrollment_16k.wav`: `prepare_s` 0.289 s, first non-zero output at sample **4613** (after the 4608 prefill), 91,384 non-zero samples; output after the 4608 latency equals the offline Linux reference with cosine **1.0**, rel **0.0**, maxdiff **0.0** over all 91,392 compared samples.
- Negative control: with a bad model dir the plugin stays unready and passes input through unchanged (cos 0.99999994, maxdiff 0.0), proving the host plumbing.
- Windows headless probe (MSVC-built `tools/voxlock_realtime_probe.cpp`, ORT 1.32 Windows): x7-longcall 2 s, 48k, 512 blocks, 11 ms pace gives cosine **0.9999999**, rel **0.0**, maxdiff **0.0** vs offline, queued=62, dropped=0, underrun=0, worker_errors=0.

APO staging: `C:\Program Files\EqualizerAPO\VSTPlugins\VoxLock\` now contains `VoxLock.dll`, `onnxruntime.dll`, `Models/`, and `enrollment_16k.wav` (SHA256 `ef673467ee69bee8217611bc62a2a3fe56c2f7f13e839470992ac32caa678174`). `C:\Program Files\EqualizerAPO\config\voxlock_example.txt` holds a **commented, non-active** snippet:

```
# Filter: ON HP Fc 110 Hz
# VSTPlugin: Library VoxLock\VoxLock.dll
```

APO config `config.txt` was not modified; the live mic chain is unchanged.

## Next single action

In Equalizer APO, uncomment/temporarily switch the capture `Device:` section to `VSTPlugin: Library VoxLock\VoxLock.dll` and listen/measure through the real Windows audio service; if APO rejects or loads faults, inspect that first. Loser choice: porting `air_mask` high-band restoration now while the live APO path is still unconfirmed.
