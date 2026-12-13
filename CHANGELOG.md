# Changelog

All notable changes to **Codepositor** will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.5.0] - 2026-12-13

### Added
- **LADSPA & CAPS Effect Suite Enabled**: Added `LadspaEffect` to `PLUGIN_LIST` (including bundled CAPS LADSPA plugins such as `AmpVTS`, `Cabinet`, `Chorus`, `Clip`, `Compress`, `Eq`, `Phaser`, `Plate`, `Plate2x2`, `Scape`) and added explicit host-compilation diagnostics in `list-effects --include-ladspa` / `--include-lv2`.
- **Pre-Master FX Stems (`--bypass-master-fx` & `mix-report` Default)**: Added `--bypass-master-fx` to `codepositor render` for exporting clean pre-master stems for external DAWs, and updated `codepositor mix-report` to measure individual track stems **pre-master FX** by default (`stems_fx_mode: pre-master`; pass `--post-master-stems` to opt into post-master stem analysis) while keeping the full Master FX chain active on the master mix.
- **Declarative `waveshaper` Curves (`curve:` & `drive:`)**: `ProjectYamlFormat` now synthesizes canonical 200-sample base64 `waveShape` blobs from declarative `curve: linear|softclip|tanh|tube|hardclip|foldback` and `drive: 0.5..10.0` attributes on `waveshapercontrols`, validated by `validate --strict` (with native GUI round-trip support tracked in `doc/roadmap.md`).
- **Rhythmic Sidechain Automation & Electronic/Phonk Patterns**: Added `electronic/sidechain-pump` (emits a native, GUI-editable `kind: automation` cubic/linear ducking clip targeting any semantic parameter), `electronic/offbeat-hats`, `electronic/buildup-roll` (with `--drop-gap`), and `phonk/cowbell-groove` (syncopated 3-3-2 tresillo).
- **Expanded Genre Mix Profiles**: Added `phonk`, `trap`, `dnb`, and `house` profiles to `--check-profile` in `mix-report` and `analyze` alongside recalibrated `lofi-rap`, `synthwave`, `edm`, `acoustic`, and `pop`.

### Changed
- **Power-Spectrum `spectral_centroid_hz` & Asset Index v3**: Aligned `AudioAnalyzer`'s `spectral_centroid_hz` calculation to the power spectrum (`|X(f)|^2`, matching `spectral_rolloff_hz`), recalibrated brightness tags (`dark`/`warm`/`bright`) and mix profile centroid ranges, and bumped `AssetIndex` to `format_version: 3` so outdated caches rebuild cleanly.
- **Master Brickwall Limiter Guidance & Strict Warning**: Documented the `compressor` Master Brickwall Limiter recipe (`peakmode: 1, rms: 0, limiter: 1, lookahead: 1, lookaheadLength: 5`) in `SKILL.md` and `codepositor schema fx`, and added a `validate --strict` warning when `compressor` enables `limiter: 1` without `peakmode: 1, rms: 0` (preserving upstream LMMS defaults).

### Fixed
- **`describe-plugin` Control Probing & UI-Only Controls**: Fixed `probeModelParamKeys()` with `QSignalBlocker` + full model snapshot/restore and multi-key disambiguation so `describe-plugin audiofileprocessor` maps `Start of sample` → `sframe` and `Loopback point` → `lframe` cleanly, and omitted unserialized UI-only models (such as `Selected graph` in `xpressive`) from `controls:`.
- **CLI Flag Consistency**: Added `--limit` / `-l` as an alias for `--top` / `-n` in `match-assets`, and accepted `--overwrite` / `-f` on `preset save`.
- **`analyze --bars-grid` Tail Labeling & `analyze-ref` One-Shot Defaults**: Trailing partial windows in `--bars-grid` are now labeled as `bars <N> (tail, <X.X>s)`, and `analyze-ref` now emits `null` for `estimated_bpm` on clips `< 2.0s` and for `detected_key` on drum / short non-tonal one-shots.

## [0.4.0] - 2026-12-13

### Added
- **CLI Single Source of Truth (`CommandSpec`) & Embedded `SKILL.md`**: All 24 subcommands now generate `codepositor --help`, `codepositor <cmd> --help`, `codepositor help <cmd>`, and `codepositor help --all` / `--help-all` from a single declarative registry. Argument validation now supports `--opt=value`, reports all unknown/incomplete options in one pass with Levenshtein `did you mean` suggestions, and rejects unexpected extra positional arguments. `data/agent/SKILL.md` is embedded into the binary via Qt resources (`:/SKILL.md`) so `codepositor init` and `import` always emit the exact canonical skill document (removing the duplicated fallback copy).
- **LV2 & LADSPA CLI Discovery, Introspection & Validation**: Added `--include-lv2`, `--include-ladspa`, `--all`, and `-q/--query` to `list-instruments` / `list-effects`; added `lv2:<uri-or-name>` and `ladspa:<file>:<plugin>` support in `describe-plugin` (emitting ready-to-paste `plugin_key:` YAML snippets); added `plugin_key:` round-trip serialization on instrument tracks and presets; and extended `validate --strict` to instantiate and verify sub-plugin ports.
- **Genre-Classified Pattern Catalog (`codepositor pattern <genre>/<name>`)**: Reorganized patterns into `general/chords`, `general/arp`, `general/backbeat`, `general/hats-16th`, `electronic/four-on-the-floor`, `electronic/rolling-bass`, and added new hip-hop generators (`hiphop/boom-bap-kick`, `hiphop/trap-hats`, `hiphop/808-bass` with `--glide` / `--glide-semitones`), `pattern list [--genre] [--role]`, and `--strum <ticks>` on `general/chords`.
- **Project Scaffolding Templates (`codepositor init --template`)**: Implemented `basic`, `electronic`, `hiphop`, and `acoustic` templates with pre-wired mixer buses, bus compression, aux reverb sends, and starter tracks.
- **Mix Diagnostics & Genre Profiles (`mix-report` / `analyze --check-profile`)**: Added automatic objective mix warnings in `mix-report` (clipping, negative L/R phase correlation, wide low-end stems, hot/quiet stem gain suggestions, and sustained notes triggered before `--bars` preroll) plus `--check-profile <lofi-rap|synthwave|edm|acoustic|pop>` on both `mix-report` and `analyze`.

### Changed
- **Default Container Workspace Mount**: `containers/codepositor-container.sh` now defaults to `$(xdg-user-dir DOCUMENTS)/codepositor/projects` (fallback: `$HOME/Documents/codepositor/projects`), matching native and 0install Codepositor installations.
- **`list-targets` Substring Filtering & Mixer Filename Aliases**: `codepositor list-targets [dir] [filter]` now performs case-insensitive substring matching on both target paths and labels (e.g., `list-targets . fcut`, `list-targets . sends`), and compiler/strict validation now accepts `mixer/*.yaml` filenames as channel aliases alongside `<index>_<slug(name)>` and numeric indexes.

### Fixed
- **`elvol` `sustain` & `delay` `LfoFrequency` Discrepancies + Full Strict Validation**: Corrected `sust` → `sustain` and `LfoTime` → `LfoFrequency` across `SKILL.md` and `codepositor schema`; extended `validate --strict` to validate `eldata.attrs`, `elvol`/`elcut`/`elres` attributes (with fuzzy Levenshtein suggestions and explicit warning on legacy inverted `sus`), `eldata/<env>/<attr>` automation targets, `presets/*.preset.yaml`, and `--file <path> --strict` (also fixing relative path resolution in `ProjectYamlFormat::compileFile`).
- **`general/chords --vel` & YAML 1.1 `bar:beat` Quoting**: `general/chords` now honors `--vel` directly unless `--accent` is explicitly specified; `emitYaml()` automatically double-quotes sexagesimal-like `bar:beat` strings (`"1:1"`, `"1:1.5"`) for full compatibility with external YAML 1.1 parsers (such as PyYAML).
- **Remaining 32-Bit Float Noise**: Applied clean 4-decimal rounding across `inspect`, `describe-plugin` (`default_params` and `--yaml-snippet`), and mixer/FX/automation serialization in `ProjectYamlFormat`.

## [0.3.0] - 2026-12-12

### Added
- **Bidirectional semantic automation targets & `codepositor list-targets`**: Canonical target grammar (`tracks/<slug>/vol|pan|pitch|params/<param>|eldata/<attr>|eldata/<env>/<attr>|fx/<idx>/<param>`, `mixer/<ch>/volume|muted|soloed|sends/<dest>|fx/<idx>/<param>`, `project/bpm|master_volume|master_pitch`) with automatic Stage 2 XML attribute-to-element promotion, clear compile/`--strict` validation errors on unresolved or invalid targets, lossless GUI round-trip serialization, live-sync target binding, and the new `list-targets` CLI command.
- **Granular GUI auto-save (`ProjectSyncManager` + `writeProjectIncremental`)**: Baseline-diffed in-memory virtual serialization writes **only** YAML files that actually changed during GUI edits (and removes deleted tracks/clips cleanly), preserving comments, `key:`, `swing:`/`humanize_*`, stable folder/clip slugs, and portable relative `samples/` paths on untouched files. Also adds live-sync reconciliation for mixer `sends:`.
- **Parallel stem rendering (`--jobs N`) & uniform-length ascending stems**: Multi-process worker pool for `codepositor mix-report` and `codepositor render --stems`, rendering stems in ascending `01..N` order with full-project uniform duration by default (`--uniform-length` / `--no-uniform-length`).
- **Declarative GUI-compatible pattern generator (`codepositor pattern`)**: Generates standard MIDI clip YAML (`rolling-bass`, `arp`, `chords`, `four-on-the-floor`, `backbeat`, `hats-16th`) directly editable in `codepositor-studio`'s Piano Roll without breaking GUI round-trip.
- **Multi-section audio analysis & compact reference summaries**: Added `analyze --sections R1,R2,...` and `--bars-grid <dur>`, plus `analyze-ref --summary`, `--max-events N` (default `64`), `--full`, and per-band `drum_summary`.
- **Multi-plugin `describe-plugin` & smarter `--yaml-snippet`**: Accepts multiple plugin names in one engine session (`describe-plugin reverbsc eq delay compressor`), removes the 16-key alphabetical cutoff (filtering tempo-sync bookkeeping keys by default), and adds `--minimal` and `--all`.
- **Architecture roadmap & technical debt tracker (`doc/roadmap.md`)**: Documents future core/GUI upgrades (native `MidiClip` looping/`repeat: N`, first-class `PatternTrack` YAML, entity-level dirty tracking, non-destructive core groove, non-singleton `Engine`, and plugin ecosystem tech debt).

### Fixed
- **Logarithmic `AutomatableModel` controls (`compressor`, `eq`)**: `describe-plugin` and `validate --strict` now introspect child `AutomatableModel` elements (`threshold`, `ratio`, `attack`, `release`, `knee`, `HPfreq`, `LPfreq`, `Peak1freq..4`, etc.), `AutomatableModel::loadSettings()` preserves `ScaleType::Logarithmic` when loading flat XML attributes (keeping GUI knobs logarithmic), non-automated log models flatten cleanly into YAML `attrs:`, and `children:` nodes omitting `id:` receive unique auto-assigned `JO-ID`s.
- **Strict CLI option validation & `groove` BPM auto-detection**: All CLI subcommands now reject unknown or incomplete options (e.g. `--humanize-ms`, `--limit`) with exit code `1`; `codepositor groove` automatically inherits `bpm` from the nearest parent `project.yaml`.
- **Delay parameter documentation (`FeebackAmount`)**: Corrected `codepositor schema` and `SKILL.md` to reflect LMMS's actual `Delay` control attribute `FeebackAmount` (without `'d'`), and added per-engine starting track volume guidance and `mix-report --preroll` documentation to `SKILL.md`.
- **YAML float noise & scale enharmonic spelling**: Eliminated IEEE-754 double noise (`0.53000000000000003`) across CLI and project YAML output, and fixed circle-of-fifths enharmonic flat spelling in `theory scale` and `validate` warnings (`C minor` → `C, D, Eb, F, G, Ab, Bb`).

## [0.2.1] - 2026-12-12

### Fixed
- Bundled transitive Qt plugin libraries and fixed `yamllint` line-length check in the 0install release workflow.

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

[0.3.0]: https://github.com/jloons/codepositor/compare/v0.2.1...v0.3.0
[0.2.1]: https://github.com/jloons/codepositor/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/jloons/codepositor/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/jloons/codepositor/releases/tag/v0.1.0
