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
- Buses: stereo input/output (same mono/stereo layout rule as `DeepFilterNetVst`); channels are summed to mono (`1/N`) and the processed mono stream is written to all channels.
- Audio callback accumulates host samples into 1536-sample (32 ms) jobs and hands them to a dedicated worker thread via a 16-slot lock-free job ring; worker calls `VoxLockEngine::push48k` with the enrolled 16 kHz voiceprint and appends processed 48 kHz samples to a lock-free output ring.
- Output ring is pre-filled with `kLatencySamples = 3 * 1536 = 4608` zero samples (~96 ms at 48 kHz) during `prepare`, matching the async startup budget and preventing startup underruns/gaps. Reported latency is 4608 samples when ready, 0 when not.
- `processBlock` sanitizes NaN/Inf; if engine is not ready (bad paths/sample rate/load error) it passes audio through unchanged.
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

Not yet built: the JUCE VST2/VST3 target requires initialized `extern/JUCE` + `extern/FST` submodules and a Windows ONNX Runtime root (`-DONNXRUNTIME_DIR=...`); no Windows ORT DLL/lib is checked into this repo. CMake configures/locates the plugin in a recursive-submodule checkout.

## Deliberate deferrals (named losers for this step)

- High-band complement (`high_48k`) and `air_mask.onnx` 7.35–24 kHz restoration: not wired; output is the processed 7.35 kHz low band. This spike's gate is ONNX stream/realtime wiring, not final brightness.
- GUI/enrollment recording: no editor; enrollment is a 16 kHz WAV path in state/env/default directory.
- Host sample rates other than 48 kHz: pass through; resampler for other rates is later.
- Stereo silent-channel mono mic path: averaging channels costs 6 dB on a single-active-channel feed; match later to APO layout handling.
- Windows VST2 build/APO load: needs `ONNXRUNTIME_DIR` and CI packaging; next step.

## Next single action

Add a Windows CI job for `VoxLockVst` that downloads ONNX Runtime (matching headers/lib/DLL), configures with `-DONNXRUNTIME_DIR=...`, builds VST2/VST3, and publishes the spike artifact; then run APO with `x7-longcall` from a copied `Models/` + `enrollment_16k.wav`.
