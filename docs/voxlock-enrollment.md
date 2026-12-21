# VoxLock enrollment workflow (Equalizer APO / VST2)

Date: 2026-12-21

## Why this matters

VoxLock is target-speaker extraction: it needs a 16 kHz mono WAV of the target
speaker's voice. The current plugin has no GUI recorder; it loads
`<enrollmentWav>` from plugin state, else `VOXLOCK_ENROLL_WAV`, else
`enrollment_16k.wav` beside the plugin DLL (normally
`C:\Program Files\EqualizerAPO\VSTPlugins\VoxLock\enrollment_16k.wav`).

A speaker mismatch is not a subtle quality issue. On the high-gain clip
`with_no_apo_config__first_lowvolume_then_highvolume_on_audiointerface_lev.mp3`,
enrolling with a non-matching 3 s test clip attenuated the output to RMS
`0.00215` versus raw `0.0328` (-23.7 dB) and dropped DNSMOS OVRL to `1.95`.
With same-recording enrollment the output preserved level (RMS `0.0351`
versus raw `0.0331`) and scored OVRL `3.153`. Always replace the default
`enrollment_16k.wav` with a clip of the person who will speak into the mic.

## Create the enrollment clip

Use 3-5 seconds of clean, continuous speech from the target speaker only:

- one speaker, no other voices, music, TV, or loud background noise;
- normal speaking level, no clipping, no leading/trailing silence;
- 3 s is the tested length; 5 s is also within the plugin's limit.

On Windows, from the repository:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\make_voxlock_enrollment.ps1 `
  -Source "C:\path\to\target-voice.wav" `
  -StartSeconds 0 `
  -DurationSeconds 3
```

The script calls ffmpeg (system `ffmpeg.exe`, else the Chocolatey ffmpeg
install; pass `-Ffmpeg "C:\path\ffmpeg.exe"` if needed), writes
16 kHz mono PCM16 WAV to the default APO plugin path, and verifies the
format/duration:

```text
enrollment: C:\Program Files\EqualizerAPO\VSTPlugins\VoxLock\enrollment_16k.wav
format=1 channels=1 sampleRate=16000 bits=16 duration=3.00s bytes=96078
```

For a custom location, add `-Output "C:\path\enrollment_16k.wav"` and point
the host at it through `VOXLOCK_ENROLL_WAV` or the VST state attribute
`enrollmentWav`. The default beside-DLL path needs no host state.

If Windows PowerShell cannot see the WSL path, copy
`tools\make_voxlock_enrollment.ps1` to a Windows folder first and run it from
there.

## Apply in Equalizer APO

1. Put the clip at `C:\Program Files\EqualizerAPO\VSTPlugins\VoxLock\enrollment_16k.wav`
   (or keep the existing default filename there).
2. Ensure the plugin files are in the same folder: `VoxLock.dll`,
   `onnxruntime.dll`, `Models\enroll.onnx`, `Models\chunk_q8_mlp.onnx`,
   `Models\config.yaml`, `Models\HOP`, `Models\air_mask.onnx`.
3. Restart the audio engine (restart Equalizer APO / `audiodg`, or reboot),
   or toggle the device so `prepareToPlay` runs again. The plugin loads and
   enrolls the WAV during prepare.
4. In `config.txt`, use the VST2 plugin line for the microphone device, for
   example:

```text
Device: Host Microphone + Aux Focusrite USB Audio {5e04...}
HP: 110 Hz
VSTPlugin: Library VoxLock\VoxLock.dll
```

5. Check the APO `audiodg` module list or log for `VoxLock.dll`,
   `onnxruntime.dll`, and `Models\air_mask.onnx`; if the engine fails to
   prepare (bad enrollment path/format), the plugin passes audio through
   rather than breaking the mic chain.

## Quick verification

- 48 kHz host only; other sample rates pass through with latency 0.
- Reported latency: **4668 samples (~97.25 ms at 48 kHz)**; with
  `air_mask.onnx`, prefill is 3840 samples, without it 4608.
- Stereo input selects the louder channel for mono extraction and writes
  the result to both channels.
- A quick headless sanity check before APO use is available with
  `tools/voxlock_realtime_probe.cpp` (Linux/WSL build in
  `docs/voxlock-vst-spike.md`) or the Windows probe; compare output RMS
  against input on the enrollment speaker's speech: a correct enrollment
  should stay near input speech level, not collapse by tens of dB.

## Remaining gap

This is a file-based workflow, not an in-plugin recorder. A plugin editor
with record/enroll/save remains the next UX improvement if this is to be
used without manual WAV preparation.

## Installed enrollment (this machine)

On 2026-12-21 the installed enrollment was regenerated from the user's
recording `with_no_apo_config__first_lowvolume_then_highvolume_on_audiointerface_lev.mp3`,
high-gain section 49-52 s (the same 3 s segment used for the objective AIR
evaluation):

```text
C:\Program Files\EqualizerAPO\VSTPlugins\VoxLock\enrollment_16k.wav
format=1 channels=1 sampleRate=16000 bits=16 duration=3.00s bytes=96078
SHA256 1f946dc5d06cd30157ec85e81b436f4c9a225e503acb59f1d693740f44a7b1db
```

The same file is staged at `C:\Tools\VoxLockVst-spike\VST\enrollment_16k.wav`.
The model itself is unchanged; restart Equalizer APO / the audio engine (or
toggle the microphone device) so the plugin reloads the new enrollment file.
