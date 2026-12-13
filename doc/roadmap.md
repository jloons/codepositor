# Codepositor — Future Core/GUI Architecture & Technical Debt

This document tracks architectural upgrades that require deeper changes to the inherited LMMS core or Qt GUI, as well as known technical debt intentionally deferred to keep `v0.3.x` lean, upstream-friendly, and 100% GUI round-trip safe.

---

## 1. Declarative Clip Looping & First-Class Pattern Reuse

### Problem
In electronic genres (synthwave, house, EDM, trap), repeating a 1–4 bar groove across 8–16 bars emits hundreds of near-identical MIDI note entries in YAML. In `v0.3.0`, this is addressed ergonomically via the CLI generator `codepositor pattern`, which writes standard MIDI clip YAML so `codepositor-studio`'s Piano Roll and Song Editor remain 100% compatible.

### Future Core/GUI Options
1. **Native `MidiClip` Loop / `repeat: N` Support**:
   - Add a native `loopLength` / `repeatCount` property to `lmms::MidiClip` (with XML serialization + Song Editor visual loop notches + Piano Roll ghost-note preview).
   - Once `MidiClip` understands looped regions natively, `repeat: N` (or `loop_length: "2b"`) in clip YAML will round-trip losslessly between CLI/agents and the GUI without flattening notes on save.
2. **First-Class YAML for `PatternTrack` / `PatternStore`**:
   - LMMS already has a native reusable pattern engine (`PatternTrack` / Beat+Bassline Editor), which today serializes via the opaque `pattern_store_raw:` fallback.
   - Designing a clean, modular YAML representation (`patterns/<slug>.yaml` + `kind: pattern` clips referencing pattern slugs) would expose LMMS's native pattern reuse directly to agents while preserving full GUI compatibility.
3. **Native `AutomationClip` Loop / `repeat: N` & External Sidechain Input in `Compressor`**:
   - Extend native looping to `AutomationClip` so rhythmic curves (such as `electronic/sidechain-pump` introduced in `v0.5.0`) do not need to emit repeated beat points across long sections.
   - Add a native external sidechain key input bus selector to `Compressor` / `CompressorControlDialog` for true audio-driven ducking without manual `peakcontrollereffect` wiring.

---

## 2. True Entity-Level Dirty Tracking in Core (`Track` / `Clip` / `MixerChannel`)

### Current Implementation (`v0.3.0`)
LMMS invokes `Song::setModified()` from ~150+ call sites across the core and GUI without identifying which entity changed. To achieve granular disk auto-save without invasively patching upstream LMMS models, `v0.3.0` uses **in-memory baseline diffing** (`ProjectYamlFormat::serializeDataFileToVirtualFiles` + `ProjectYamlFormat::writeProjectIncremental`):
- Full in-memory serialization takes ~2–5 ms for typical songs and writes **only** the modified YAML file(s) to disk (zero disk churn, zero clobbering of untouched files).

### Future Core Upgrade
- Introduce per-entity dirty tracking (`DirtyScope`: Manifest, `Track`, `Clip`, `MixerChannel`) on `Model` / `Track` / `Clip` / `MixerChannel`.
- This will eliminate even in-memory serialization of untouched entities on very large projects (50+ tracks / thousands of notes) and allow immediate targeted writes on single-widget edits.

---

## 3. First-Class Core Metadata & Non-Destructive Clip Groove

Currently, several Codepositor-specific concepts live at the YAML layer and are preserved on GUI save via disk metadata merging or untouched-file baseline diffing:
- **`key` signature (`project.yaml`)**: Should become a first-class property on `lmms::Song` (persisted in `<head>`, editable in the GUI toolbar, and wired into Piano Roll scale highlighting).
- **`preset:` inheritance (`track.yaml`)**: Should be tracked natively on `InstrumentTrack` so modifying a track's `vol`/`pan`/`mixer_channel` in the GUI keeps `preset:` plus only overridden `params:` rather than flattening the whole patch.
- **Non-destructive clip groove (`swing`, `humanize_timing_ms`, `humanize_vel`)**: Currently baked at YAML compile time; editing a note in the Piano Roll overwrites the clip with baked timestamps. Storing groove parameters natively on `MidiClip` (applied at playback/render time with a toggleable "Bake Groove" action in the GUI) will make groove 100% non-destructive across CLI and GUI.
- **Native Parametric `WaveShaper` (`curve` & `drive`) + Asymmetric Saturation (`tube`)**:
  - In `v0.5.0`, the YAML compiler synthesizes `curve: linear|softclip|tanh|tube|hardclip|foldback` + `drive: 0.5..10.0` directly into LMMS's canonical 200-sample base64 `waveShape` blob. Because `WaveShaperControls` currently only knows the raw `waveShape` array, editing and saving that channel/track in `codepositor-studio` flattens `curve:`/`drive:` back into an opaque `waveShape` blob.
  - Furthermore, LMMS's `WaveShaperEffect` indexes the lookup table via `qAbs(s[i])` (strictly odd-symmetric `f(-x) = -f(x)`), so true even-harmonic asymmetric `tube` saturation is not representable without extending the plugin DSP.
  - **Future Core/GUI Upgrade**: Add native `curve` mode & `drive` models to `WaveShaperControls` + `WaveShaperControlDialog` (preserving declarative YAML across GUI round-trips unless the user switches to freehand drawing), and support bipolar/asymmetric transfer curves (or a dedicated `Saturator` plugin).
- **GUI Stem Export & Compressor Limiter Ergonomics**:
  - Expose *Bypass Master FX* (`--bypass-master-fx`) and configurable reverb tail duration in `codepositor-studio`'s track export dialog for full parity with the CLI.
  - Add a one-click *Brickwall Limiter* mode/preset button in `CompressorControlDialog` (`peakmode: 1, rms: 0, limiter: 1, lookahead: 1`) without altering upstream LMMS's historical default constructor values (`rms: 1, peakmode: 0`).

---

## 4. Comment- & Formatting-Preserving YAML Round-Trip (AST-Aware Writer)

`yaml-cpp` does not preserve comments or custom flow/block formatting when emitting a modified `YAML::Node`. While `v0.3.0`'s baseline-diffed auto-save ensures **untouched** files keep all comments and formatting intact, any file **actively edited in the GUI** is regenerated cleanly without comments.
- A future AST/CST-aware YAML patcher (updating only changed scalar/map nodes in-place) would preserve comments even inside GUI-modified files.

---

## 5. Instantiable (Non-Singleton) Audio Engine

`lmms::Engine` is a process-wide singleton (`Engine::init()`, `Engine::getSong()`, `Engine::mixer()`). Consequently:
- `v0.3.0` parallelizes `render --stems` and `mix-report` using a bounded pool of worker subprocesses (`QProcess` with `--jobs N`).
- Refactoring `Engine` / `Song` / `Mixer` to support independent instances would enable in-process thread-pool rendering without process startup overhead and allow faster batched CLI commands.

---

## 6. Live Sync Edge Cases (`ProjectSyncManager`)

Items to refine when expanding the GUI live-sync engine:
- **Live track reordering**: Reordering entries under `tracks:` in `project.yaml` without requiring a full project reload.
- **Live `controllers` / `scales` / `keymaps` reconciliation**: Currently only loaded on full project open.
- **Track & clip renames**: Detecting file renames cleanly so open `TrackView` / `InstrumentTrackWindow` / `PianoRoll` editors stay attached instead of closing and reopening.
- **Partial `track.yaml` live edits**: Updating `vol`/`pan`/`mixer_channel`/`params` without reconstructing the entire `Instrument` plugin when the instrument type has not changed.

---

## 7. Plugin Ecosystem Technical Debt

- **Legacy upstream LMMS XML quirks**:
  - `Delay` effect uses `FeebackAmount` (missing the `'d'`) as its serialized XML attribute name.
  - Native effect control tags have inconsistent casing (`ReverbSCControls`, `CompressorControls`, `Eq`, `Delay`, `stereoenhancercontrols`, `waveshapercontrols`, `bassboostercontrols`).
- **External plugin formats (LV2 / LADSPA / VST)**:
  - **Completed in `v0.4.0`–`v0.5.0` (LV2 & LADSPA CLI + CAPS)**: `list-instruments`/`list-effects` (`--include-lv2`, `--include-ladspa`, `--all`, `-q`), `describe-plugin lv2:<uri>` / `ladspa:<file>:<plugin>` with `plugin_key:` YAML snippets, `plugin_key:` round-trip on instrument tracks and presets, `validate --strict` validation of sub-plugin port keys, and `LadspaEffect` (including bundled CAPS LADSPA suite) enabled in `PLUGIN_LIST`.
  - **Remaining**: extend the same introspection/binding path to VST plugins when built with `WANT_VST=ON`.
- **Cross-instrument default gain calibration**:
  - **Addressed in `v0.4.0`–`v0.5.0` (CLI diagnostics)**: `mix-report` measures individual stems **pre-master FX** by default (`--post-master-stems` opt-in), emits automatic gain/headroom/phase/sustained-note warnings, aligns `spectral_centroid_hz` with `spectral_rolloff_hz` on the power spectrum (`AssetIndex` v3), and supports 9 genre targets (`--check-profile lofi-rap|synthwave|edm|acoustic|pop|phonk|trap|dnb|house`).
  - **Remaining**: optional auto-gain normalization helpers at render/preview time.
