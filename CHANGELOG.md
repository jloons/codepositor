# Changelog

All notable changes to **Codepositor** will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.2.0] - 2026-12-12

### Added
- **`codepositor schema [project|track|clip|mixer|fx|preset]`**: Concise YAML schema reference covering `base_note`, `eldata` filter types (`ftype` 0–7 and `fwet`), native `fx_chain` control tags, mixer `sends`, per-note `detune`, automation clips, presets, and groove attributes.
- **`codepositor mix-report [dir] [--bars A-B] [--preroll N]`**: Single-command master + per-track stem rendering and acoustic analysis table (`slug`, `peak_db`, `lufs_approx_db`, `clipping_samples`, `centroid_hz`, `stereo_width`, `lr_correlation`, `silent`).
- **`codepositor validate --strict`**: Semantic validation verifying installed instruments/effects, live plugin parameter keys and effect `controls[].tag`/`attrs` (with case-insensitive suggestions such as `o1` → `O1`), sample/preset file resolution, mixer channel existence, and mixer send-cycle detection.
- **`codepositor describe-plugin <name> --yaml-snippet`**: Ready-to-paste YAML block generation for both instruments and audio effects, plus `--full` to expand truncated binary/base64 blobs.
- **`codepositor theory progression "<chords>" [--voice-lead] [--range C3-G4]`**: Smooth voice-led chord progression generator with bass note extraction, extended/altered jazz chord parser (`7b9`, `7#9`, `7#11`, `7alt`, `m7b5`, `dim7`, `maj7#11`, `6/9`, `13b9`, etc.), and proper enharmonic note spelling (`A7b9` → `Bb4`).
- **`codepositor groove <clip.yaml>` & declarative YAML groove**: Support for `swing`, `swing_grid`, `humanize_timing_ms`, `humanize_vel`, and `humanize_seed` directly in MIDI clip YAML files and via the `groove` CLI command.
- **`codepositor render --preroll <bars>`**: Preroll support for `--bars` slices (e.g., `--preroll 1b`) with automatic WAV trimming so sustained notes, pads, and reverb tails enter the slice cleanly.
- **`codepositor synth` filters, pink noise & fades**: Added `pink()`, `lp(x, hz, q)`, `hp(x, hz, q)`, `bp(x, hz, q)` expression primitives and `--lowpass`, `--highpass`, `--fade-in`, `--fade-out`, and clickless `--fade-loop` post-processing flags.
- **Global `--verbose` CLI flag**: Suppresses internal LMMS/Qt/LV2/PERFLOG logs by default so `stdout` stays strictly parseable YAML/JSON; passes logs to `stderr` when `--verbose` is set.
- **Expanded bundled `SKILL.md`**: Unified `data/agent/SKILL.md` and `codepositor init` template with uppercase `O1`/`O2` `xpressive` examples, verified native effect control tags (`ReverbSCControls`, `CompressorControls`, `Delay`, `stereoenhancercontrols`, etc.), YAML cheat sheet, asset path guide, and quantitative mixing targets.

### Fixed
- **Crash (`list-instruments` / `list-effects` SIGSEGV)**: Null-guarded `Engine::getLv2Manager()` and `Engine::getLADSPAManager()` in `Lv2SubPluginFeatures` and `LadspaSubPluginFeatures` when discovering plugins without initializing `Engine`.
- **Crash (Non-deterministic SIGSEGV on `xpressive` & mixer `fx_chain` renders)**: Guarded `base64::decode` + `graphModel::setSamples()` calls against empty/omitted base64 attributes (and fixed memory leaks) across `Xpressive`, `WaveShaper`, `Watsyn`, `BitInvader`, `Vibed`, `DynamicsProcessor`, `FreeBoy`, and `MultitapEcho`; made `MixerChannel::m_queued` atomic and bounds-checked `Mixer::mixToChannel()`.
- **Crash (`analyze --help` & missing audio files SIGSEGV)**: Fixed `SampleDecoder::decodeSampleDS()` null dereference when `Engine::audioEngine()` is not initialized, and added uniform `-h`/`--help` support (exit code `0`) across all 23 CLI subcommands.
- **`render --tracks <slug>`**: Matched against actual track directory slugs (with clear errors listing valid slugs when nothing matches instead of silently rendering silence).
- **`render --stems` filename regex & naming**: Fixed invalid PCRE2 escape in `FILENAME_FILTER` (`\x00` instead of `\0000`) and named stems cleanly using track slugs (e.g. `01_rhodes.wav`).
- **`describe-plugin` for audio effects & controls**: Added full effect introspection (`controls_tag`, `default_params`, `controls`), live state-perturbation probing to link every control to its exact `param:` key, enum value mappings, and default truncation of large base64 blobs.
- **`search-assets` path consistency & preset filtering**: Prefixed project-tier paths with `samples/` and `presets/`, resolved sample paths relative to project root during YAML compilation, and excluded presets for uncompiled plugins by default (pass `--include-unavailable` to include them).
- **`compare` similarity & diff sign consistency**: Unified all delta metrics (including `tail_decay_diff_ms`) to `candidate - reference` and updated `compareFiles()` similarity to reflect EQ, stereo width, reverb tail, dynamics, and MFCC differences.
- **Specific scale warnings & clipping-free starter project**: Out-of-scale warnings now point to exact clip YAML files with offending notes and positions; `codepositor init` starter track levels were lowered so default renders have `clipping_samples: 0`.
- **0install feed digest generation**: Fixed duplicate `sha256new_sha256new_...` prefix in `.github/workflows/release-0install.yml` by stripping `sha256new_` (`sed -E 's/^sha256new[_=]//'`), added CI digest validation, and exported GPG public keys using the full 40-character fingerprint.

## [0.1.0] - 2026-12-11

### Added
- Initial **Codepositor** fork of LMMS with dual binaries (`codepositor` headless CLI and `codepositor-studio` GUI).
- 2-stage granular YAML project format (`project.yaml`, `mixer/*.yaml`, `tracks/<slug>/track.yaml`, `clips/*.yaml`, reusable `*.preset.yaml`), bidirectional GUI live sync (`ProjectSyncManager`), and modern LMMS (1.2+) `.mmp`/`.mmpz` import.
- `ProceduralSynth` (`codepositor synth`), native FFTW DSP `AudioAnalyzer` (`analyze`, `analyze-ref`, `compare`), 3-tier acoustic `AssetIndex` (`index`, `search-assets`, `match-assets`), and `MusicalNotation` (`theory`, `import-midi`).
- Multi-stage Debian Podman/Docker images (`cli` and `gui`), bundled `SKILL.md`, English documentation, bash completions, and CI pipelines (Linux AppImage/0install, Windows, macOS).

[0.2.0]: https://github.com/jloons/codepositor/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/jloons/codepositor/releases/tag/v0.1.0
