# Codepositor CLI Reference

The `codepositor` binary is a headless command-line interface designed for both humans and AI coding agents.

* **Default output format**: Compact YAML (low token footprint, consistent with project files).
* **Global format flags**: `--format yaml|json` or `--json`.
* **Exit codes**: `0` on success, non-zero on validation/usage/runtime error.

---

## Project Lifecycle

### `codepositor init <dir> [--name <name>] [--template <name>]`
Creates a new YAML project directory containing `project.yaml`, `mixer/00_master.yaml`, a starter synth track + clip, `presets/`, `samples/`, `blobs/`, `.gitignore`, and `SKILL.md`.

### `codepositor open [dir]`
Launches the desktop GUI (`codepositor-studio`) on the specified project directory.

### `codepositor import <project.mmp|mmpz> <target-dir>`
Converts a modern LMMS (1.2 / 1.3+) project file into a modular Codepositor YAML project directory. Legacy pre-1.2 projects are rejected cleanly.

### `codepositor import-midi <file.mid> --track <slug> [--project <dir>] [--clip <name>] [--midi-track <n>]`
Parses a Standard MIDI File (SMF Type 0 or 1) and writes a clean YAML clip into `tracks/<slug>/clips/<clip>.yaml`.

### `codepositor validate [dir] [--file <path>]`
Runs the 2-stage granular YAML compiler:
* With `--file <path>`: Stage 1 unit compilation & validation on a single file with `file:line:column` diagnostics.
* Without `--file`: Full Stage 1 + Stage 2 cross-file link validation (unique slugs, presets, blobs, samples, mixer channels, and optional `key` harmonic warnings).

### `codepositor inspect [dir]`
Prints a compact overview of BPM, time signature, key, length in bars, tracks (slug, instrument, mixer channel, clip/note counts), mixer channels + FX, and local samples/presets.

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
* `--limit <n>` — max results (default: 25).

### `codepositor list-instruments` / `list-effects` / `list-samples [--query <text>]`
Fast listing of installed instruments, audio effects, and available samples.

### `codepositor describe-plugin <name>`
Instantiates a plugin headlessly and prints its real parameter names, types (`float`, `int`, `bool`, `combo`), min/max ranges, step sizes, and default values.

### `codepositor theory scale|chord <expr> [--octave <range|n>] [--inversion <n>]`
Deterministic music theory lookup backed by LMMS's built-in `ChordTable`:
```bash
codepositor theory scale "F# dorian" --octave 3-4
codepositor theory chord "Cmaj9" --octave 4 --inversion 1
```

### `codepositor preset save <track-slug> <name> [--project <dir>] [--global]`
Extracts a track's instrument, parameters, sound shaping, and FX chain into a reusable `<slug>.preset.yaml` file (project-local or global user library).

### `codepositor preset install <file.preset.yaml>`
Installs a project preset into `~/.local/share/codepositor/presets/` so it is indexed and reusable across all projects.

### `codepositor synth <expr> -o <out.wav> [options...]`
Renders a mathematical / floatbeat / bytebeat expression directly to a stereo WAV sample:
* `--expr-r <expr>` — optional independent right-channel formula.
* `--duration <sec>` — sample duration in seconds (default: `1.0`).
* `--samplerate <hz>` — output sample rate (default: `44100`).
* `--freq <hz>` — base frequency variable `f` (default: `220`).
* `--bytebeat` — interpret integer output modulo 256 as `-1..+1`.
* `--no-normalize` — disable automatic peak normalization.

---

## Build & Audio Verification

### `codepositor render [dir] -o <out> [options...]`
Renders the project headlessly ("build"):
* Full song export (`wav`, `flac`, `ogg`, `mp3`): `codepositor render . -o dist/song.mp3`
* Partial bar slice: `--bars <start>-<end>` (1-based inclusive, e.g. `--bars 5-8`)
* Track filter: `--tracks <slug1,slug2>` (renders only matching tracks)
* Per-track stems: `--stems` (writes individual track files into output directory `-o dist/stems/`)
* Quality options: `-f <wav|flac|ogg|mp3>`, `-s <samplerate>`, `-b <bitrate>`, `--float`

### `codepositor analyze <audio|dir> [--from <T>] [--to <T>] [--bpm <N>]`
Outputs loudness (`peak_db`, `rms_db`, `lufs_approx_db`), clipping, silence detection, 7-band EQ (`sub`..`air`), spectral centroid/rolloff, stereo width/correlation, attack/decay/tail decay, modulation periodicity, detected pitch, and inferred acoustic tags.

### `codepositor analyze-ref <audio> [--role auto|melody|bass|drums|chords] [--from <T>] [--to <T>] [--bpm <N>]`
Extracts musical structure + FX profile from a reference audio clip or external Level-B stem:
* Estimated BPM, key, global chromagram, and onset timestamps.
* `melody`/`bass`: YIN monophonic pitch tracking → candidate note sequence.
* `drums`: 3-band (`kick`/`snare`/`hihat`) rhythm hit list.
* `chords`: bar-windowed chord progression timeline.

### `codepositor match-assets <audio> [--kind sample|preset] [--category <cat>] [--from <T>] [--to <T>] [--top <N>]`
Ranks assets from the merged 3-tier index by acoustic timbre similarity over active audio frames.

### `codepositor compare <candidate.wav> <reference.wav> [--from <T>] [--to <T>] [--ref-from <T>] [--ref-to <T>]`
Computes an actionable acoustic diff (`similarity`, loudness delta, 7-band EQ deltas, stereo width delta, reverb tail delta, crest factor delta, brightness delta, and concrete sound-design `hints`).
