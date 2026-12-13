# Codepositor CLI Reference

The `codepositor` binary is a headless command-line interface designed for both humans and AI coding agents.

* **Default output format**: Compact YAML (low token footprint, consistent with project files).
* **Global flags**: `--format yaml|json`, `--json`, `--verbose` (routes internal LMMS/Qt/LV2/PERFLOG logs to `stderr`), `-h`/`--help` (supported uniformly on every subcommand, plus `codepositor help <cmd>` and `codepositor help --all` / `--help-all` generated from a single `CommandSpec` source of truth). `--opt=value` syntax is supported and unknown/incomplete flags report fuzzy `did you mean` suggestions.
* **Exit codes**: `0` on success, non-zero on validation/usage/runtime error.

---

## Project Lifecycle

### `codepositor init <dir> [--name <name>] [--template basic|electronic|hiphop|acoustic]`
Creates a new YAML project directory containing `project.yaml`, `mixer/00_master.yaml` (plus genre-ready mixer buses and aux reverb when using `--template electronic|hiphop|acoustic`), starter track(s), `presets/`, `samples/`, `blobs/`, `.gitignore`, and the canonical embedded `SKILL.md`.

### `codepositor open [dir]`
Launches the desktop GUI (`codepositor-studio`) on the specified project directory.

### `codepositor import <project.mmp|mmpz> <target-dir>`
Converts a modern LMMS (1.2 / 1.3+) project file into a modular Codepositor YAML project directory. Legacy pre-1.2 projects are rejected cleanly.

### `codepositor import-midi <file.mid> --track <slug> [--project <dir>] [--clip <name>] [--midi-track <n>]`
Parses a Standard MIDI File (SMF Type 0 or 1) and writes a clean YAML clip into `tracks/<slug>/clips/<clip>.yaml`.

### `codepositor validate [dir] [--file <path>] [--strict]`
Runs the 2-stage granular YAML compiler:
* With `--file <path>`: Stage 1 unit compilation & validation on a single file with `file:line:column` diagnostics.
* Without `--file`: Full Stage 1 + Stage 2 cross-file link validation (unique slugs, presets, blobs, sample paths, mixer channels & send-cycle detection, and optional `key` harmonic warnings pointing to the exact clip file and out-of-scale notes).
* With `--strict`: Additionally verifies that all referenced instruments and effects (including LV2/LADSPA sub-plugins via `plugin_key:`) are installed, validates every `params:` key, `eldata` / `elvol` / `elcut` / `elres` attribute, `presets/*.preset.yaml`, and effect `controls[].tag`/`attrs` key against live plugin schemas (with fuzzy Levenshtein/prefix suggestions), and promotes missing mixer channels to errors. Works both project-wide and with `--file <path> --strict`.

### `codepositor inspect [dir]`
Prints a compact overview of BPM, time signature, key, length in bars, tracks (slug, instrument, mixer channel, clip/note counts), mixer channels + FX, and local samples/presets.

### `codepositor schema [project|track|clip|mixer|fx|preset]`
Prints a concise, commented YAML schema reference for Codepositor project files (`base_note`, `eldata` filter types, native `fx_chain` control tags, `sends`, per-note `detune`, automation clips, `preset:`, and groove fields).

---

## Asset Discovery, Theory & Sound Design

### `codepositor index [--project <dir>] [--rebuild]`
Builds or refreshes the incremental acoustic asset indexes (`user` and `project` tiers, plus `factory` fallback if no precomputed index is present).

### `codepositor search-assets [options...]`
Queries the merged 3-tier index (`project` > `user` > `factory`):
* `--query <text>` — substring match on filename, path, or acoustic/metadata tags.
* `--scope <project|user|factory>` — restrict search tier.
* `--kind <sample|preset>` — filter asset kind.
* `--category <name>` — filter folder category (e.g., `drums`, `basses`, `TripleOscillator`).
* `--bright <dark|warm|bright>` — spectral brightness filter.
* `--sub-min <0..1>` — minimum sub+bass energy ratio.
* `--decay-max <ms>` — maximum decay duration in milliseconds.
* `--tonal` / `--noisy` — harmonicity filter.
* `--include-unavailable` — include presets for plugins not compiled in the current build (excluded by default).
* `--limit <n>` — max results (default: 25).

### `codepositor list-instruments` / `list-effects` / `list-samples`
* `list-instruments [--include-lv2] [--include-ladspa] [--all] [-q <text>]`
* `list-effects [--include-lv2] [--include-ladspa] [--all] [-q <text>]`
* `list-samples [--query <text>] [--category <cat>] [--limit 50] [--project <dir>]`

### `codepositor list-targets [project-dir] [filter]`
Lists all canonical automatable semantic target paths (`tracks/<slug>/eldata/fcut`, `tracks/<slug>/vol`, `tracks/<slug>/params/<param>`, `tracks/<slug>/fx/<idx>/<param>`, `mixer/<ch>/volume`, `mixer/<ch>/sends/<dest>`, `project/bpm`, etc.) with `label`, `min`, `max`, current `value`, and `scale: log` when logarithmic. `[filter]` performs case-insensitive substring matching on `target` and `label` (e.g. `list-targets . fcut`, `list-targets . sends`). Compiler targets also accept numeric mixer index aliases (`mixer/5/sends/0`) and mixer YAML filenames (`mixer/05_reverb_aux/sends/0`).

### `codepositor describe-plugin <name|lv2:URI|ladspa:PLUGIN> [name2 ...] [--full] [--yaml-snippet] [--minimal|--all]`
Instantiates one or more native, LV2 (`lv2:<uri-or-name>`), or LADSPA (`ladspa:<file>:<plugin>`) instrument or audio effect plugins headlessly in a single engine session and prints `controls_tag`, `plugin_key` (for sub-plugins), cleanly rounded `default_params`, and `controls` linked to exact `param:` keys, ranges, `scale: log`, and enum mappings. `--yaml-snippet` emits all primary controls ready to paste into `track.yaml` or `fx_chain`.

### `codepositor theory scale|chord|progression <expr> [options...]`
Deterministic music theory lookup with jazz/altered chord support, proper enharmonic spelling, and voice-led progressions:
```bash
codepositor theory scale "D dorian" --octave 3-4
codepositor theory chord "A7b9" --octave 3 --inversion 0
codepositor theory progression "Dm9 G13 Cmaj9 A7b9" --voice-lead --range C3-G4
```

### `codepositor groove <clip.yaml> [--swing 0.62] [--grid 1/8] [--humanize-timing 8] [--humanize-vel 6] [--bpm <auto>] [--seed 42]`
Applies swing and deterministic timing/velocity humanization directly to a MIDI clip YAML file. Automatically detects `bpm` from the nearest parent `project.yaml` when `--bpm` is omitted.

### `codepositor pattern <genre>/<name>|list [options...]`
Generates standard, 100% GUI-compatible MIDI or automation clip YAML with YAML 1.1-safe quoted `bar:beat` positions:
* `codepositor pattern list [--genre general|electronic|hiphop|phonk] [--role drums|bass|harmony|melody|automation]` — lists the structured catalog.
* **General**: `general/chords` (supports `--strum <ticks>` and respects `--vel` directly unless `--accent` is passed), `general/arp`, `general/backbeat`, `general/hats-16th`.
* **Electronic**: `electronic/four-on-the-floor`, `electronic/rolling-bass`, `electronic/offbeat-hats`, `electronic/buildup-roll` (supports `--drop-gap`), `electronic/sidechain-pump` (emits a native `kind: automation` ducking clip targeting `--target <path>` with `--depth`, `--recovery`, `--base`, `--progression`).
* **Hip-Hop**: `hiphop/boom-bap-kick`, `hiphop/trap-hats`, `hiphop/808-bass` (supports `--glide` and `--glide-semitones <N>` for phrase-ending `detune:` slides).
* **Phonk**: `phonk/cowbell-groove` (syncopated 3-3-2 tresillo cowbell melody over `--chords` or `--note`).
* Options: `--chords "<C1 C2 ...>"`, `--bars <N>`, `--bars-per-chord <N>`, `--rate <dur>`, `--direction <up|down|updown|random>`, `--note <pitch>`, `--octave <N>`, `--range <C3-G4>`, `--vel <N>`, `--accent <N>`, `--gate <0.1..1.0>`, `--swing <0.5..0.75>`, `--strum <ticks>`, `--glide`, `--glide-semitones <N>`, `--target <path>`, `--depth <0..1>`, `--recovery <0.1..1.0>`, `--base <val>`, `--progression <cubic|linear>`, `--drop-gap`, `--position <pos>`, `--name <title>`, `--seed <N>`, `-o <clip.yaml>`.

### `codepositor preset save <track-slug> <name> [--project <dir>] [--global] [--overwrite]`
Extracts a track's instrument, parameters, sound shaping, and FX chain into a reusable `<slug>.preset.yaml` file (project-local or global user library; overwrites existing files).

### `codepositor preset install <file.preset.yaml>`
Installs a project preset into `~/.local/share/codepositor/presets/` so it is indexed and reusable across all projects.

### `codepositor synth <expr> -o <out.wav> [options...]`
Renders a mathematical / floatbeat / bytebeat expression directly to a stereo WAV sample:
* `--expr-r <expr>` — optional independent right-channel formula.
* `--duration <sec>` — sample duration in seconds (default: `1.0`).
* `--samplerate <hz>` — output sample rate (default: `44100`).
* `--freq <hz>` — base frequency variable `f` (default: `220`).
* `--lowpass <hz>` / `--highpass <hz>` — post-process 2-pole Butterworth filters.
* `--fade-in <sec>` / `--fade-out <sec>` — cosine fade-in / fade-out.
* `--fade-loop <sec>` — seamless crossfade loop overlap for clickless ambient/texture loops.
* `--bytebeat` — interpret integer output modulo 256 as `-1..+1`.
* `--no-normalize` — disable automatic peak normalization.
* Supports `pink()`, `lp(x, hz, q)`, `hp(x, hz, q)`, and `bp(x, hz, q)` primitives directly in expressions.

---

## Build & Audio Verification

### `codepositor render [dir] -o <out> [options...]`
Renders the project headlessly ("build"):
* Full song export (`wav`, `flac`, `ogg`, `mp3`): `codepositor render . -o dist/song.mp3`
* Partial bar slice: `--bars <start>-<end>` (1-based inclusive, e.g. `--bars 5-8`) with optional `--preroll <bars>` (e.g. `--preroll 1b`)
* Track filter: `--tracks <slug1,slug2>` (matches folder slugs or track names; fails clearly if none match)
* Per-track stems: `--stems` (writes ascending slug-named files like `01_rhodes.wav` into `-o dist/stems/`, parallelized across CPU cores via `--jobs <N>`, aligned to full project length by default via `--uniform-length`; pass `--no-uniform-length` to stop per track, and `--bypass-master-fx` to export clean pre-master stems)
* Quality options: `-f <wav|flac|ogg|mp3>`, `-s <samplerate>`, `-b <bitrate>`, `--float`

### `codepositor mix-report [dir] [--bars START-END] [--preroll 1b] [--jobs N] [--post-master-stems] [--check-profile <profile>]`
Renders master mix (with Master FX chain) + per-track stems (**pre-master FX** by default; pass `--post-master-stems` to include Master FX on stems) in parallel in one command and returns a compact mixing report with master metrics, per-track metrics (`slug`, `peak_db`, `lufs_approx_db`, `clipping_samples`, `centroid_hz`, `stereo_width`, `lr_correlation`, `silent`), automatic objective warnings (clipping, negative phase correlation, wide low-end stems, hot/quiet stem gain hints, and sustained notes triggered prior to `--bars` preroll), and optional genre target verification (`--check-profile lofi-rap|synthwave|edm|acoustic|pop|phonk|trap|dnb|house`).

### `codepositor analyze <audio|dir> [--from <T>] [--to <T>] [--bpm <N>] [--sections R1,R2,...] [--bars-grid 4b] [--check-profile <profile>]`
Outputs loudness (`peak_db`, `rms_db`, `lufs_approx_db`), clipping, silence detection, 7-band EQ (`sub`..`air`), power-spectrum centroid/rolloff, stereo width/correlation, attack/decay/tail decay, modulation periodicity, detected pitch, inferred acoustic tags, and optional `--check-profile` evaluation. Pass `--sections 0-9.4,9.4-28.2,...` or `--bars-grid 4b` (BPM auto-detected from `project.yaml`; trailing partial windows are labeled as `(tail, Xs)`) to inspect the full song dynamic arc in a single command.

### `codepositor analyze-ref <audio> [--role auto|melody|bass|drums|chords] [--from <T>] [--to <T>] [--bpm <N>] [--summary] [--max-events 64] [--full]`
Extracts musical structure + FX profile from a reference audio clip or external Level-B stem:
* Estimated BPM (`null` for short one-shots `< 2s`), key (`null` for drum/short non-tonal one-shots), global chromagram, and `drum_summary` hit counts by band.
* Event lists (`extracted_notes`, `drum_hits`) default to a cap of `--max-events 64` (pass `--summary` for overview only, or `--full` for all events).
* `melody`/`bass`: YIN monophonic pitch tracking → candidate note sequence.
* `drums`: 3-band (`kick`/`snare`/`hihat`) rhythm hit list.
* `chords`: bar-windowed chord progression timeline.

### `codepositor match-assets <audio> [--kind sample|preset] [--category <cat>] [--from <T>] [--to <T>] [--top <N>|--limit <N>]`
Ranks assets from the merged 3-tier index by acoustic timbre similarity over active audio frames.

### `codepositor compare <candidate.wav> <reference.wav> [--from <T>] [--to <T>] [--ref-from <T>] [--ref-to <T>]`
Computes an actionable acoustic diff (`similarity`, loudness delta, 7-band EQ deltas, stereo width delta, reverb tail delta, crest factor delta, brightness delta, and concrete sound-design `hints`).
