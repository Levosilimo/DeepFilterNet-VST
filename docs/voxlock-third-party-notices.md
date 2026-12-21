# VoxLock third-party notices and model provenance

Date: 2026-12-21

This repository ships/integrates third-party model weights and code. The
top-level project is AGPL-3.0-only (see `LICENSE`); the components below keep
their own licenses and attribution texts, copied under `licenses/`.

## Model assets (distilled x7-longcall package)

| File | Source | SHA256 | License |
|---|---|---|---|
| `Models/enroll.onnx` | `YamiSukkehirho/voxlock-distill` (`x7-longcall-fd64x4-h256/onnx`) derived from `arbazsiddiqui/voxlock` | `88b7ed5f9d85a525dfb22f439d31421cc36e9e0a72074f8a07671bb22814ca77` | Apache-2.0 |
| `Models/chunk_q8_mlp.onnx` | `YamiSukkehirho/voxlock-distill` (`x7-longcall-fd64x4-h256/onnx`) | `87bf46400b83ef25433bd014753e978e8e24d5327cfd92c9d760267af6b8514a` | Apache-2.0 |
| `Models/config.yaml` | `YamiSukkehirho/voxlock-distill` (`x7-longcall-fd64x4-h256/onnx`) | `90efa1b7ff50669afeca013986cc053a8145fa0c554ee954ef5dc390ebebefc4` | Apache-2.0 (see package) |
| `Models/HOP` | `YamiSukkehirho/voxlock-distill` (`x7-longcall-fd64x4-h256/onnx`) | `51e8ea280b44e16934d4d611901f3d3afc41789840acdff81942c2f65009cd52` | Apache-2.0 (see package) |
| `Models/air_mask.onnx` | `nope-e/voxlock-vst` commit `358576280c2b324fa530babf7cc0ce70087b7f9f` | `d6791b245c23cffcbe557f6d698ce32414d336d8774b63b57d54797d440fc501` | MIT (code/model package; see notice) |

The `voxlock-distill` package is a distilled derivative of `arbazsiddiqui/voxlock`
(Apache-2.0). See:

- `licenses/voxlock-Apache-2.0.txt` — upstream VoxLock Apache-2.0
- `licenses/voxlock-distill-Apache-2.0.txt` — voxlock-distill Apache-2.0
- `licenses/nope-e-voxlock-vst-MIT.txt` — nope-e/voxlock-vst MIT
- `licenses/voxlock-vst-THIRD_PARTY_NOTICES.txt` — nope-e/voxlock-vst notices

## Runtime and DSP components

- **ONNX Runtime** 1.32.0 Windows x64 DLL, Microsoft, MIT:
  `licenses/onnxruntime-MIT.txt` (also see upstream `LICENSES`/`ThirdPartyNotices.txt`).
- **`DeepFilterNetVst/VoxLockAir.h`, `VoxLockEngine` resampler/STFT/ERB/GRU**
  are a C++ port following `nope-e/voxlock-vst` (`src/air.rs`,
  `src/engine.rs`, `src/resampler.rs`) at commit
  `358576280c2b324fa530babf7cc0ce70087b7f9f`; MIT notice above applies to the
  ported code portions.
- **DNSMOS** (`sig_bak_ovr.onnx`, Microsoft DNS-Challenge) was used only as
  an evaluation tool and is not bundled in the plugin package. Its model
  SHA256 is `269fbebdb513aa23cddfbb593542ecc540284a91849ac50516870e1ac78f6edd`.

## CI packaging checks

The Windows `build-voxlock-vst` CI job verifies the model SHA256 values above
and copies `licenses/` and this notice into the staged package next to the VST
and VST3 artifacts. If the upstream URLs move, update the hashes and this
table together.
