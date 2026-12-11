# Codepositor — AI Agent Music Production Skill

You are working inside a **Codepositor** project directory. Every musical element of the song—tempo, key, mixer routing, instruments, effects, patterns, MIDI clips, per-note detune curves, and automations—is stored as clean, modular YAML files. The `codepositor` CLI is your compiler, debugger, synthesizer, audio analyzer, and build tool.

> **Output format**: All `codepositor` inspection and analysis commands output **compact YAML by default** (pass `--json` if you need JSON).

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
│           └── <clip>.yaml     # MIDI notes (with optional detune curves), automation points, or sample refs
├── presets/                    # Project-local reusable presets (*.preset.yaml)
├── samples/                    # Project-local audio assets (.wav, .ogg, .flac)
├── blobs/                      # Opaque plugin binary chunks / large XML subtrees
└── .codepositor-ui.yaml        # GUI window geometry (gitignored)
```

---

## 2. Standard Agent Composition Loop

Follow the same disciplined edit-compile-test loop used in software engineering:

1. **Inspect the project**:
   ```bash
   codepositor inspect .
   ```
2. **Discover sounds & plugins before guessing names**:
   ```bash
   # Search merged 3-tier index (project > user > factory) by tags and acoustic properties
   codepositor search-assets --kind sample --category drums --query kick --sub-min 0.5 --decay-max 300
   codepositor search-assets --kind preset --query bass
   codepositor list-instruments
   codepositor list-effects
   codepositor describe-plugin tripleoscillator
   ```
3. **Verify exact music theory** (zero semitone/transposition slips):
   ```bash
   codepositor theory scale "F# minor" --octave 2-5
   codepositor theory chord "F#m9" --octave 3 --inversion 1
   ```
4. **Edit YAML files directly**:
   - Positions use 1-based `bar:beat` (`"1:1"`, `"1:1.5"`, `"2:3"`), bars (`"4b"`), fractions (`"1/8"`, `"1/8."`, `"1/8t"`), or raw ticks (`"96t"`).
   - Pitches use standard note names (`C4`, `F#3`, `Bb5`).
   - Include per-note expression (`vel`, `pan`, and `detune:` pitch-bend curves for 808 glides/slides/vibrato).
5. **Validate granularly**:
   ```bash
   codepositor validate . --file tracks/01_synth/clips/01_intro.yaml
   codepositor validate .
   ```
   Fix all `error` diagnostics (`file:line:column`) and review optional `warning` diagnostics (e.g., notes outside `project.yaml`'s `key`).
6. **Build & verify audio**:
   ```bash
   # Fast partial render of just the edited bars/tracks
   codepositor render . --bars 1-4 --tracks 01_synth -o /tmp/preview.wav
   codepositor analyze /tmp/preview.wav

   # Full song build (wav, flac, ogg, mp3) or per-track stems
   codepositor render . -o dist/song.wav
   codepositor render . --stems -o dist/stems/
   ```

---

## 3. Matching Reference Audio & External Level-B Stems

When given a reference audio clip (or separated instrument stems from an external separation tool):

```bash
# Analyze a specific time window of a stem or reference clip
codepositor analyze-ref stems/bass.wav --from 16s --to 24s --role bass
codepositor analyze-ref stems/drums.wav --from 0:08 --to 0:16 --role drums
codepositor analyze-ref stems/chords.wav --from 0:00 --to 0:16 --role chords

# Find presets or samples whose timbre best matches a reference slice
codepositor match-assets stems/drums.wav --from 4.00s --to 4.35s --kind sample --category drums --top 8

# Import external MIDI transcription directly into a YAML clip
codepositor import-midi transcription/melody.mid --track 02_lead --clip 01_melody
```

### Closed-Loop FX & Sound-Design Matching (`compare`)
Once the preset and notes are in place, iteratively match EQ, brightness, stereo width, reverb tail, and compression against the reference:

```bash
codepositor render . --bars 1-4 --tracks 02_lead -o /tmp/lead.wav
codepositor compare /tmp/lead.wav ref/lead.wav --from 0s --to 8s
```

Use the `delta` and `hints` fields to adjust `eldata` filter cutoff, `fx_chain` effects (EQ, ReverbSC, Delay, Compressor, StereoEnhancer, WaveShaper), or track gain, then re-render and re-compare until `similarity` converges.

---

## 4. Custom Sound Design & Reusable Presets

* **Reusable YAML presets**:
  ```bash
  codepositor preset save 02_lead "Warm Analog Lead"           # Project-local: presets/warm_analog_lead.preset.yaml
  codepositor preset save 02_lead "Warm Analog Lead" --global  # Global user library (auto-indexed)
  codepositor preset install presets/warm_analog_lead.preset.yaml
  ```
  Reference a preset in any `track.yaml` via `preset: presets/warm_analog_lead.preset.yaml` and override any parameter in `params:` or `fx_chain:`.
* **Real-time formula synthesis (`xpressive`)**:
  Write polyphonic mathematical / floatbeat synth patches directly in `track.yaml`:
  ```yaml
  instrument: xpressive
  params:
    o1: "sinew(t*f + 0.4*sinew(2*t*f)) * exp(-3*t)"
    o2: "sinew(t*f*1.003 + 0.4*sinew(2*t*f)) * exp(-3*t)"
  ```
* **Procedural WAV sample generation (`synth`)**:
  Render custom one-shots, percussion, risers, or floatbeat/bytebeat textures to `samples/`:
  ```bash
  codepositor synth "sin(tau*(140*exp(-22*t)+48)*t)*env(0.002,0.18)" -o samples/punchy_kick.wav --duration 0.45
  codepositor synth "((i>>6)|(i>>2))&(i>>4)" --bytebeat -o samples/glitch_tex.wav --duration 1.5
  ```
  Run `codepositor index` or any `search-assets` command inside the project and new samples/presets are indexed automatically.
