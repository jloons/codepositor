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
   codepositor list-instruments
   codepositor list-effects
   codepositor list-targets . 01_synth          # Discover exact automatable paths (tracks/..., mixer/..., project/...)
   codepositor describe-plugin tripleoscillator reverbsc eq compressor --yaml-snippet
   ```
3. **Verify exact music theory, voice-leading & generate repetitive patterns**:
   ```bash
   codepositor theory scale "C minor" --octave 2-5
   codepositor theory chord "A7b9" --octave 3 --inversion 0
   codepositor theory progression "Cm9 Abmaj7 Fm9 Gm7" --voice-lead --range C3-G4
   # Generate GUI-compatible MIDI clip YAML for repetitive patterns without writing hundreds of lines by hand
   codepositor pattern rolling-bass --chords "Cm9 Abmaj7 Fm9 Gm7" --bars 8 --octave 2 -o tracks/02_bass/clips/01_drop.yaml
   codepositor pattern arp --chords "Cm9 Abmaj7 Fm9 Gm7" --bars 8 --direction updown -o tracks/04_arp/clips/01_drop.yaml
   codepositor pattern hats-16th --bars 8 --swing 0.55 -o tracks/07_hats/clips/01_drop.yaml
   ```
4. **Edit YAML files directly**:
   - Positions use 1-based `bar:beat` (`"1:1"`, `"1:1.5"`, `"2:3"`), bars (`"4b"`), fractions (`"1/8"`, `"1/8."`, `"1/8t"`), or raw ticks (`"96t"`).
   - Pitches use standard note names (`C4`, `F#3`, `Bb5`).
   - Include per-note expression (`vel`, `pan`, `detune:` pitch-bend curves) and optional declarative groove (`swing: 0.62`, `humanize_timing_ms: 8`, `humanize_vel: 6`) or bake with `codepositor groove <clip.yaml>`.
5. **Validate granularly & strictly**:
   ```bash
   codepositor validate . --file tracks/01_synth/clips/01_intro.yaml
   codepositor validate . --strict        # Checks sample paths, installed plugins, param names & mixer cycles
   ```
   Fix all `error` diagnostics (`file:line:column`) and review optional `warning` diagnostics (e.g., exact notes outside `project.yaml`'s `key`).
6. **Build & verify audio**:
   ```bash
   # Fast partial render (pass --preroll 1b so sustained notes/pads/reverb tails enter the slice cleanly)
   codepositor render . --bars 5-8 --preroll 1b --tracks 01_synth -o /tmp/preview.wav
   codepositor analyze /tmp/preview.wav

   # One-command parallel master + per-track stem loudness/clipping/EQ/stereo report (supports --preroll & --jobs)
   codepositor mix-report . --bars 5-8 --preroll 1b

   # Multi-section dynamic arc analysis in one command
   codepositor analyze dist/song.wav --bars-grid 4b --bpm 102

   # Full song build (wav, flac, ogg, mp3) or parallel uniform-length slug-named per-track stems
   codepositor render . -o dist/song.wav
   codepositor render . --stems -o dist/stems/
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
      attrs: {amt: 1, att: 0.01, hold: 0, dec: 0.4, sust: 0.6, rel: 0.35}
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
* `delay` → `Delay` (`DelayTimeSamples`, **`FeebackAmount`** — note LMMS historical spelling without `'d'`, `LfoTime`, `LfoAmount`, `OutGain`)
* `compressor` → `CompressorControls` (`threshold`, `ratio`, `attack`, `release`, `knee`, `outGain`, `inGain`, `mix` — flat `attrs:` preserve logarithmic knob scales in GUI)
* `stereoenhancer` → `stereoenhancercontrols` (`width`)
* `eq` → `Eq` (`HPactive`, `HPfreq`, `LPactive`, `LPfreq`, `Peak1active..Peak4active`, `Peak1freq..Peak4freq`, `Peak1gain..Peak4gain`, `Inputgain`, `Outputgain`)
* `waveshaper` → `waveshapercontrols` | `bassbooster` → `bassboostercontrols` | `amplifier` → `AmplifierControls`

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

# Find presets or samples whose timbre best matches a reference slice
codepositor match-assets stems/drums.wav --from 4.00s --to 4.35s --kind sample --category drums --top 8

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

Use `codepositor mix-report .` and `codepositor analyze` to mix quantitatively:

* **Headroom & Dynamics**: `clipping_samples: 0`, master `peak_db` between `-1.0` and `-3.0 dB`, `lufs_approx_db` around `-14` to `-20 dB` (lofi/jazz softer, EDM/pop louder).
* **Stereo Image**: Master `lr_correlation > 0.5`; bass/sub/kick tracks mono (`stereo_width < 0.05`); pads/keys/reverb wider (`stereo_width` `0.15–0.45`).
* **Spectral Balance (`spectral_centroid_hz`)**:
  * Lofi / Jazz / Neo-Soul: `900 – 1600 Hz`
  * Indie / Acoustic / R&B: `1400 – 2400 Hz`
  * Pop / Electronic / EDM: `2000 – 3500 Hz`
* **Starting Track `vol` Guide by Instrument Engine** (prevents ~25 dB initial mix mismatches):
  * `xpressive` (formula synth): `vol: 110 – 180` (quieter default output)
  * `tripleoscillator` / `monstro`: `vol: 70 – 130`
  * `audiofileprocessor` (normalized drums/one-shots from `codepositor synth`): `vol: 30 – 65`
* **Sustained Notes & `--bars`**: When rendering or running `mix-report` on a mid-song slice (`--bars 5-8`), long notes or ambient beds triggered before bar 5 won't sound unless you pass `--preroll 1b` (or enough bars to cover the trigger bar).
