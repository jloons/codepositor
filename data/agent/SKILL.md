# Codepositor — AI Agent Music Production Skill

You are working inside a **Codepositor** project directory. Every musical element of the song—tempo, key, mixer routing, instruments, effects, patterns, MIDI clips, per-note detune curves, groove/humanization, and automations—is stored as clean, modular YAML files. The `codepositor` CLI is your compiler, debugger, synthesizer, audio analyzer, and build tool.

> **Output format**: All `codepositor` inspection and analysis commands output **compact YAML by default** (pass `--json` if you need JSON). Internal LMMS/Qt/LV2/PERFLOG logs are suppressed by default (pass `--verbose` to route them to `stderr`).

---

## 1. Project Layout

```text
<project-root>/
├── project.yaml                # Global BPM, time_signature, optional key, master_volume, tracks order
├── mixer/
│   └── 00_master.yaml          # Mixer channels (index, volume, sends, fx_chain)
├── tracks/
│   └── <slug>/
│       ├── track.yaml          # Instrument (or preset ref), params, eldata, fx_chain, mixer_channel
│       └── clips/
│           └── <clip>.yaml     # MIDI notes (with optional detune/swing/humanize), automation points, or sample refs
├── presets/                    # Project-local reusable presets (*.preset.yaml)
├── samples/                    # Project-local audio assets (.wav, .ogg, .flac)
├── blobs/                      # Opaque plugin binary chunks / large XML subtrees
└── .codepositor-ui.yaml        # GUI window geometry (gitignored)
```

---

## 2. Standard Agent Composition Loop

Follow the same disciplined edit-compile-test loop used in software engineering:

1. **Inspect the project & YAML schemas**:
   ```bash
   codepositor inspect .
   codepositor schema                     # Full YAML reference (or: schema track|clip|mixer|fx|preset)
   ```
2. **Discover sounds & plugins before guessing names**:
   ```bash
   # Search merged 3-tier index (project > user > factory) by tags and acoustic properties
   codepositor search-assets --kind sample --category drums --query kick --sub-min 0.5 --decay-max 300
   codepositor search-assets --kind preset --query bass
   codepositor list-instruments                 # Pass --include-lv2 / --include-ladspa / --all for external plugins
   codepositor list-effects                     # Pass --include-lv2 / --include-ladspa / --all -q <text>
   codepositor list-targets . fcut              # Case-insensitive substring filter (e.g. fcut, sends, 01_synth)
   codepositor describe-plugin tripleoscillator reverbsc eq compressor --yaml-snippet
   codepositor describe-plugin lv2:<uri> --yaml-snippet  # Also supports ladspa:<file>:<plugin>
   ```
3. **Verify exact music theory, voice-leading & generate genre-classified patterns**:
   ```bash
   codepositor theory scale "C minor" --octave 2-5
   codepositor theory chord "A7b9" --octave 3 --inversion 0
   codepositor theory progression "Cm9 Abmaj7 Fm9 Gm7" --voice-lead --range C3-G4
   # Inspect the <genre>/<name> pattern catalog and generate GUI-compatible MIDI or automation clip YAML
   codepositor pattern list --genre electronic
   codepositor pattern general/chords --chords "Dm9 Bbmaj7 Gm9 Am7" --bars 4 --vel 84 --strum 3 -o tracks/01_keys/clips/01_chords.yaml
   codepositor pattern electronic/rolling-bass --chords "Cm9 Abmaj7 Fm9 Gm7" --bars 8 --octave 2 -o tracks/02_bass/clips/01_drop.yaml
   codepositor pattern electronic/offbeat-hats --bars 8 -o tracks/06_ohats/clips/01_drop.yaml
   codepositor pattern electronic/buildup-roll --bars 4 --drop-gap -o tracks/07_snare/clips/01_build.yaml
   codepositor pattern electronic/sidechain-pump --target mixer/02_bass/volume --rate 1/4 --depth 0.45 --recovery 0.75 --bars 8 -o tracks/08_sc/clips/01_pump.yaml
   codepositor pattern hiphop/boom-bap-kick --bars 4 -o tracks/05_kick/clips/01_beat.yaml
   codepositor pattern hiphop/trap-hats --bars 4 -o tracks/06_hats/clips/01_hats.yaml
   codepositor pattern hiphop/808-bass --chords "Dm9 Bbmaj7 Gm9 Am7" --bars 4 --glide -o tracks/02_bass/clips/01_808.yaml
   codepositor pattern phonk/cowbell-groove --chords "Fm Db" --bars 4 -o tracks/03_cowbell/clips/01_lead.yaml
   ```
4. **Edit YAML files directly**:
   - Positions use 1-based `bar:beat` (`"1:1"`, `"1:1.5"`, `"2:3"`), bars (`"4b"`), fractions (`"1/8"`, `"1/8."`, `"1/8t"`), or raw ticks (`"96t"`).
   - Pitches use standard note names (`C4`, `F#3`, `Bb5`).
   - Include per-note expression (`vel`, `pan`, `detune:` pitch-bend curves) and optional declarative groove (`swing: 0.62`, `humanize_timing_ms: 8`, `humanize_vel: 6`) or bake with `codepositor groove <clip.yaml> --swing 0.60 --humanize-timing 6 --humanize-vel 6` (canonical flag is `--humanize-timing`, not `--humanize-ms`).
5. **Validate granularly & strictly**:
   ```bash
   codepositor validate . --file tracks/01_synth/clips/01_intro.yaml
   codepositor validate . --file tracks/01_synth/track.yaml --strict
   codepositor validate . --strict        # Checks plugins, params, eldata/envelopes, presets, samples & mixer cycles
   ```
   Fix all `error` diagnostics (`file:line:column`) and review optional `warning` diagnostics (e.g., exact notes outside `project.yaml`'s `key`).
6. **Build & verify audio**:
   ```bash
   # Fast partial render (--tracks preserves linked automation tracks; pass --preroll 1b for sustained tails)
   codepositor render . --bars 5-8 --preroll 1b --tracks 01_synth -o /tmp/preview.wav
   codepositor analyze /tmp/preview.wav

   # One-command parallel master + pre-master FX per-track stem report with warnings & genre profile check
   codepositor mix-report . --bars 5-8 --preroll 1b --check-profile phonk

   # Multi-section dynamic arc analysis (BPM auto-detected from project.yaml when inside a project)
   codepositor analyze dist/song.wav --bars-grid 4b --check-profile phonk

   # Full song build (wav, flac, ogg, mp3) or parallel uniform-length stems (add --bypass-master-fx for clean DAW stems)
   codepositor render . -o dist/song.wav
   codepositor render . --stems --bypass-master-fx -o dist/stems/
   ```

---

## 3. Compact YAML Cheat Sheet

### Track (`tracks/<slug>/track.yaml`)
```yaml
name: Warm Keys
type: instrument
instrument: tripleoscillator   # or `preset: presets/warm_keys.preset.yaml`
vol: 70                        # 0..200
pan: 0                         # -100..+100
base_note: A3                  # Default A3; set `base_note: C4` for audiofileprocessor drums/one-shots!
use_master_pitch: true         # Set false on drums/percussion
mixer_channel: 1               # 0 = Master; 1..64 = mixer/*.yaml bus
params:
  wavetype0: 2                 # 0=sine, 1=triangle, 2=saw, 3=square, 4=moogsaw, 5=exp, 6=noise, 7=user
  vol0: 55
eldata:
  attrs:
    fwet: 1                    # 1 enables the filter! 0 bypasses it
    ftype: 0                   # 0=LowPass, 1=HiPass, 2=BandPassCSG, 3=BandPassCZPG, 4=Notch, 5=AllPass, 6=Moog, 7=2xLowPass
    fcut: 2400                 # Hz
    fres: 0.7
  children:
    - tag: elvol
      attrs: {amt: 1, att: 0.01, hold: 0, dec: 0.4, sustain: 0.6, rel: 0.35}
fx_chain:
  enabled: true
  effects:
    - name: reverbsc
      on: true
      wet: 0.25
      controls:
        - tag: ReverbSCControls
          attrs: {size: 0.78, color: 6500, input_gain: 0, output_gain: 0}
```

### Native Effect Control Tags (`codepositor describe-plugin <fx> --yaml-snippet`)
* `reverbsc` → `ReverbSCControls` (`size`, `color`, `input_gain`, `output_gain`)
* `delay` → `Delay` (`DelayTimeSamples`, **`FeebackAmount`** — note LMMS historical spelling without `'d'`, `LfoFrequency`, `LfoAmount`, `OutGain`)
* `compressor` → `CompressorControls` (`threshold`, `ratio`, `attack`, `release`, `knee`, `outGain`, `inGain`, `mix` — flat `attrs:` preserve logarithmic knob scales in GUI)
  * **Master Brickwall Limiter recipe** (LMMS defaults `compressor` to `rms: 1, peakmode: 0`, which lets peaks clip unless explicitly overridden):
    ```yaml
    - name: compressor
      on: true
      wet: 1.0
      controls:
        - tag: CompressorControls
          attrs: {threshold: -1.5, ratio: 20, attack: 0.01, release: 60, knee: 0, limiter: 1, peakmode: 1, rms: 0, lookahead: 1, lookaheadLength: 5}
    ```
* `stereoenhancer` → `stereoenhancercontrols` (`width`)
* `eq` → `Eq` (`HPactive`, `HPfreq`, `LPactive`, `LPfreq`, `Peak1active..Peak4active`, `Peak1freq..Peak4freq`, `Peak1gain..Peak4gain`, `Inputgain`, `Outputgain`)
* `waveshaper` → `waveshapercontrols` (supports declarative `curve: linear|softclip|tanh|tube|hardclip|foldback` + `drive: 0.5..10.0` compiled to `waveShape` Base64; note that editing the channel in GUI flattens `curve`/`drive` to a `waveShape` blob):
  ```yaml
  - name: waveshaper
    on: true
    wet: 1.0
    controls:
      - tag: waveshapercontrols
        attrs: {inputGain: 1.4, outputGain: 0.9, curve: tanh, drive: 3.5}
  ```
* `bassbooster` → `bassboostercontrols` | `amplifier` → `AmplifierControls` | LADSPA/CAPS → `ladspaeffect` with `plugin_key: {file: caps, plugin: ...}` (`list-effects --include-ladspa`)

### Mixer Bus (`mixer/01_keys.yaml`)
```yaml
index: 1
name: Keys Bus
volume: 0.9
fx_chain:
  enabled: true
  effects:
    - name: compressor
      on: true
      wet: 1.0
      controls:
        - tag: CompressorControls
          attrs: {threshold: -14, ratio: 2.5, attack: 15, release: 120}
sends:
  - {channel: 0, amount: 1.0}
  - {channel: 4, amount: 0.35}
```

### MIDI Clip (`tracks/<slug>/clips/01_main.yaml`) & Automation Clip
```yaml
name: Main Groove
kind: midi
position: "1:1"
length: "4b"
swing: 0.60                    # optional declarative swing (0.50..0.75)
swing_grid: "1/8"
humanize_timing_ms: 6          # optional deterministic timing jitter (+/- ms)
humanize_vel: 8                # optional deterministic velocity jitter (+/- vel)
notes:
  - {at: "1:1", note: C4, len: "1/2", vel: 95}
  - at: "1:3"
    note: G3
    len: "1/2"
    vel: 100
    detune:                    # per-note pitch bend curve (offset from note start)
      - {at: "0", semitones: 0}
      - {at: "1/4", semitones: -2.0}
```
```yaml
# Automation clip (`tracks/<auto-slug>/clips/01_sweep.yaml`) — run `codepositor list-targets` for valid paths!
name: Filter Sweep
kind: automation
position: "1:1"
length: "4b"
progression: linear            # discrete | linear | cubic
targets:
  - tracks/01_synth/eldata/fcut
points:
  - {at: "1:1", value: 450}
  - {at: "4:4", value: 3600}
```

### Asset Path Rules
* **Project-local samples**: `src: samples/<file>.wav` (matches `search-assets --scope project` output directly).
* **Factory samples**: `src: drums/<file>.ogg` (e.g., `drums/kick01.ogg`).
* **`audiofileprocessor` pitch**: LMMS defaults `base_note: A3`. For drums and one-shots, set `base_note: C4` and trigger on `C4` so playback speed is 1.0x.

---

## 4. Matching Reference Audio & External Stems

```bash
# Analyze a specific time window of a stem or reference clip (use --summary for compact overview, --max-events N to cap hits)
codepositor analyze-ref stems/bass.wav --from 16s --to 24s --role bass --summary
codepositor analyze-ref stems/drums.wav --from 0:08 --to 0:16 --role drums
codepositor analyze-ref stems/chords.wav --from 0:00 --to 0:16 --role chords

# Find presets or samples whose timbre best matches a reference slice (--top / -n or --limit / -l)
codepositor match-assets stems/drums.wav --from 4.00s --to 4.35s --kind sample --category drums --limit 8

# Import external MIDI transcription directly into a YAML clip
codepositor import-midi transcription/melody.mid --track 02_lead --clip 01_melody

# Closed-loop FX & EQ matching (all delta fields are candidate - reference)
codepositor render . --bars 1-4 --tracks 02_lead -o /tmp/lead.wav
codepositor compare /tmp/lead.wav ref/lead.wav --from 0s --to 8s
```

---

## 5. Custom Sound Design (`xpressive` vs `synth`) & Presets

* **Reusable YAML presets**:
  ```bash
  codepositor preset save 02_lead "Warm Analog Lead"           # Project-local: presets/warm_analog_lead.preset.yaml
  codepositor preset save 02_lead "Warm Analog Lead" --global  # Global user library (auto-indexed)
  codepositor preset install presets/warm_analog_lead.preset.yaml
  ```
  Reference in any `track.yaml` via `preset: presets/warm_analog_lead.preset.yaml` and override any parameter in `params:` or `fx_chain:`.
* **Real-time polyphonic formula synth (`xpressive`)**:
  > **IMPORTANT**: Parameter keys in `xpressive` are **UPPERCASE** (`O1`, `O2`, `PAN1`, `PAN2`, `A1..A3`, `RELTRANS`). Lowercase `o1`/`o2` will be ignored (caught by `validate --strict`)!
  * Phase units: `sinew(x)`, `trianglew(x)`, `saww(x)`, `squarew(x)`, `expw(x)` expect cycles in `[0, 1]` (so use `sinew(t*f)`). Also supports `integrate(...)`, `exp`, `tanh`, `t`, `f`, `rel`, `A1..A3`.
  ```yaml
  instrument: xpressive
  params:
    O1: "sinew(t*f + 0.35*sinew(2*t*f)) * exp(-2.5*t)"
    O2: "sinew(t*f*1.003 + 0.35*sinew(2*t*f)) * exp(-2.5*t)"
  ```
* **Procedural WAV sample synthesis (`synth`)**:
  * Phase units: `sin(x)`/`cos(x)` use **radians** (`sin(tau*f*t)`), while `sinew(x)`/`saww(x)`/`squarew(x)`/`trianglew(x)` use cycles `[0, 1]`.
  * Built-ins: `t`, `i`, `sr`, `dur`, `f`, `pi`, `tau`, `env(att, dec)`, `noise()`, `pink()`, `lp(x, hz, q)`, `hp(x, hz, q)`, `bp(x, hz, q)`, `tanh`, `clamp`, `abs`, `exp`, `pow`.
  * Post-FX flags: `--lowpass <hz>`, `--highpass <hz>`, `--fade-in <sec>`, `--fade-out <sec>`, `--fade-loop <sec>` (clickless seamless loop!).
  ```bash
  codepositor synth "sin(tau*(140*exp(-22*t)+48)*t)*env(0.002,0.18)" -o samples/punchy_kick.wav --duration 0.45
  codepositor synth "lp(pink(), 1400)*0.3" --expr-r "lp(pink(), 1400)*0.3" -o samples/vinyl_bed.wav --duration 4.0 --fade-loop 0.25
  codepositor synth "((i>>6)|(i>>2))&(i>>4)" --bytebeat -o samples/glitch_tex.wav --duration 1.5
  ```

---

## 6. Audio Engineering & Verification Targets

Use `codepositor mix-report . --check-profile <lofi-rap|synthwave|edm|acoustic|pop|phonk|trap|dnb|house>` and `codepositor analyze` to mix quantitatively (individual stems in `mix-report` are measured **pre-master FX** by default; pass `--post-master-stems` to include Master FX on stems):

* **Headroom & Dynamics**: `clipping_samples: 0`, master `peak_db` between `-1.0` and `-3.0 dB`, `lufs_approx_db` around `-14` to `-20 dB` (lofi/jazz softer, EDM/phonk/dnb louder).
* **Stereo Image & Phase Safety**:
  * Master `lr_correlation > 0.5`; bass/sub/kick tracks mono (`stereo_width < 0.05`); pads/keys/reverb wider (`stereo_width` `0.15–0.45`).
  * **Avoid phase cancellation (`lr_correlation < 0`)**: do not combine `stereoenhancer` with opposing `finel`/`finer` or `stphdetun` on `tripleoscillator`. Instead, detune across oscillators (`finel0: -5, finer0: -5` vs `finel1: 5, finer1: 5`), pan oscillators moderately (`pan0: -25, pan1: 25`), and add natural width via an aux `reverbsc` send.
* **Spectral Balance (power-spectrum `spectral_centroid_hz`, aligned with `spectral_rolloff_hz`)**:
  * Lofi / Trap / Phonk: `220 – 1800 Hz`
  * Acoustic / Synthwave / House: `350 – 2100 Hz`
  * Pop / EDM / DnB: `400 – 2600 Hz`
* **Starting Track `vol` Guide by Instrument Engine** (prevents ~25 dB initial mix mismatches):
  * `xpressive` (polyphonic chords with normalized formulas): `vol: 45 – 75`
  * `xpressive` (monophonic / soft single-voice patch): `vol: 100 – 160`
  * `tripleoscillator` / `monstro`: `vol: 70 – 130`
  * `audiofileprocessor` (normalized drums/one-shots from `codepositor synth`): `vol: 30 – 65`
* **Sustained Notes, Loops & Mixer Target Slugs**:
  * Split long ambient/vinyl loop beds (`audiofileprocessor` with `looped: 1`) into `2b–4b` note blocks instead of one `24b` note so `--bars` slices and `mix-report` always trigger them cleanly without huge `--preroll`.
  * Canonical mixer target slugs in `list-targets` derive from `<index>_<slug(name)>` (e.g. `mixer/05_dark_hall_reverb/sends/0`), and compiler targets also accept the numeric index alias (`mixer/5/sends/0`) or mixer YAML filename (`mixer/05_reverb_aux/sends/0`).
  * `render --tracks <slug>` automatically keeps linked automation tracks active.

---

## 7. CLI Command Reference (Single Source of Truth)

Run `codepositor help <command>` or `codepositor help --all` for full option details.

<!-- BEGIN CLI_HELP -->
```text
Usage: codepositor <command> [options...]

Project Commands:
  init <dir> [--name <name>] [--template <name>]
                                       Create a new YAML project directory
  open [project-dir|project.yaml]      Launch codepositor-studio GUI on a project
  import <project.mmp|mmpz> <target-dir>
                                       Import a modern LMMS (1.2+) project into YAML
  import-midi <file.mid> --track <slug> [options...]
                                       Import a Standard MIDI File into a YAML track clip
  validate [dir] [--file <path>] [--strict]
                                       Validate YAML project, params, eldata, samples & mixer routing
  inspect [dir]                        Print compact project overview (BPM, tracks, mixer, assets)
  schema [project|track|clip|mixer|fx|preset]
                                       Print concise YAML reference for Codepositor project files

Assets, Theory & Sound Design:
  index [--rebuild] [--project <dir>] [--factory-out <yaml>]
                                       Build or refresh acoustic asset indexes (project/user/factory)
  search-assets [query] [options...]   Search merged 3-tier asset index (project > user > factory)
  list-instruments [options...]        List installed instrument plugins (native + optional LV2/LADSPA)
  list-effects [options...]            List installed audio effect plugins (native + optional LV2/LADSPA)
  list-samples [options...]            List available audio samples
  list-targets [dir] [filter]          List canonical automatable semantic target paths with ranges & values
  describe-plugin <name|lv2:URI|ladspa:PLUGIN> [name2 ...] [options...]
                                       Inspect native, LV2 or LADSPA plugin params, controls & YAML snippet
  theory <scale|chord|progression> "<expr>" [options...]
                                       Compute scales, jazz/altered chords & voice-led progressions
  groove <clip.yaml> [options...]      Apply swing and deterministic timing/velocity humanization to a MIDI clip
  pattern <genre>/<name>|list [options...]
                                       Generate GUI-compatible MIDI clip YAML for genre-classified patterns
  preset <save|install> ... [options...]
                                       Save track patches as reusable .preset.yaml (overwrites existing) or install globally
  synth "<expr>" -o <out.wav> [options...]
                                       Render mathematical / floatbeat / bytebeat expression to stereo WAV

Build & Audio Verification:
  render [dir] -o <out> [options...]   Export full mix, partial bar slices, or parallel uniform-length stems
  mix-report [dir] [options...]        Render & analyze master + every track stem in parallel in one call
  analyze <audio|dir> [options...]     Analyze loudness, 7-band EQ, stereo image, dynamics & section arc
  analyze-ref <audio> [options...]     Extract BPM, key, rhythm hits, melody/chords & FX profile from reference audio
  match-assets <audio> [options...]    Find closest presets/samples in the 3-tier index by timbre similarity
  compare <candidate.wav> <reference.wav> [options...]
                                       Diff loudness, 7-band EQ, stereo, reverb tail & dynamics (candidate - reference)

Global Options:
  --format <yaml|json>                 Output format (default: yaml)
  --json                               Shorthand for --format json
  --verbose                            Print internal LMMS/Qt/LV2/PERFLOG logs to stderr
  -h, --help                           Show this help message and exit
  --help-all, help --all               Show full help for all commands and options
  -v, --version                        Show version information and exit
```
<!-- END CLI_HELP -->
