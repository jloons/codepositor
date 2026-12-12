# Codepositor Architecture

Codepositor turns a music project into a structured source-code repository where **the YAML directory tree is the single source of truth**.

---

## Core Design Principles

1. **No brittle GUI remote-control bindings**: Instead of wrapping hundreds of UI widgets in RPC/MCP schemas, both humans (via `codepositor-studio`) and AI agents (via standard file tools and `codepositor` CLI) operate directly on clean, modular YAML files.
2. **Dual binaries, shared engine**: `codepositor` (headless CLI) and `codepositor-studio` (Qt GUI) share the exact same `lmmsobjs` engine and plugin ecosystem, while keeping isolated user configuration (`~/.codepositorrc.xml`) and install directories (`lib/codepositor`, `share/codepositor`) so Codepositor coexists cleanly alongside upstream LMMS.
3. **2-Stage Granular Compiler**:
   - **Stage 1 — Unit Compile** (`ProjectYamlFormat::compileFile`): parses and validates a single YAML file in isolation, translating human/AI-readable musical notation into LMMS ticks and reporting exact `file:line:column` diagnostics.
   - **Stage 2 — Link Stage** (`ProjectYamlFormat::compileProject`): resolves cross-file references (track order, reusable `.preset.yaml` inheritance, `blobs/`, `samples/`, mixer channels, semantic automation IDs, and optional scale/key warnings) into a canonical `DataFile` DOM.
4. **Granular Live Sync (GUI ↔ Disk)**:
   - `ProjectSyncManager` recursively monitors the project tree with `QFileSystemWatcher`, debouncing (200 ms external / 400 ms auto-save), and SHA-256 content-hash echo suppression.
   - **GUI → Disk**: edits mark the project dirty and trigger baseline-diffed granular auto-save (`writeProjectIncremental`), writing **only** files whose canonical YAML actually changed while preserving comments, `key:`, `swing:`, and relative `samples/` paths in untouched files, and persisting UI window geometry separately to `.codepositor-ui.yaml` (gitignored).
   - **Disk → GUI**: external edits are unit-validated first; invalid YAML shows non-blocking diagnostics without corrupting live audio state. Simultaneous GUI/disk edits surface a non-blocking conflict banner (*Reload from disk* / *Keep local*).
   - **Granular Reconciliation**: valid changes mutate only the affected `Clip` (including live semantic automation target binding), `Track`, `MixerChannel` (including `sends:`), or `Song` header on the Qt main thread wrapped in `Engine::audioEngine()->requestChangeInModel()` / `doneChangeInModel()`.
   - **Safe Window Teardown**: deleting a track externally detaches `PianoRoll` and `AutomationEditor` if viewing its clips, removes its `TrackView` (closing `InstrumentTrackWindow`, `MidiCCRackView`, and `EffectControlDialog`s), and destroys its `Instrument` (terminating remote plugin GUIs like ZynAddSubFX/VST via `RemotePlugin`).
5. **3-Tier Merged Acoustic Asset Index (`project` > `user` > `factory`)**:
   - **Factory tier** (`data/index/factory-assets.yaml`): precomputed during CI/build for 0 ms startup.
   - **User global tier** (`~/.cache/codepositor/user-index.yaml`): incrementally updated by `(path, mtime, size)` on first CLI query, via `codepositor index`, or in the background—never blocking GUI startup.
   - **Project tier** (`.codepositor-cache/project-index.yaml`): incrementally scanned on every query inside a project so zero project-local resources are ever missed.
6. **Deterministic Native C++ DSP (`AudioAnalyzer`)**:
   - Powered by `SampleDecoder` and `fftw3f` with zero heavy ML runtime dependencies.
   - Supports loudness/clipping checks, 7-band EQ, stereo width, post-onset reverb tail decay, envelope modulation periodicity, MFCC timbre fingerprinting, YIN monophonic pitch tracking, 3-band drum onset grids, bar-windowed chromagram chords, multi-section analysis, and actionable differential comparisons (`compare`).
   - Heavy polyphonic stem-separation / transcription models (Level B) are intentionally decoupled to external companion services whose `.wav` stems and `.mid` outputs Codepositor natively consumes via `analyze-ref`, `match-assets`, and `import-midi`.

---

## Roadmap & Technical Debt

See [roadmap.md](roadmap.md) for planned future core/GUI architectural upgrades (native `MidiClip` looping/`repeat: N`, first-class `PatternTrack` YAML, entity-level dirty tracking, non-destructive core groove, non-singleton `Engine`, and tracked technical debt).
