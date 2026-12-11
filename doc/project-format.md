# YAML Project Format Reference

A Codepositor project is a standard directory identified by a single root manifest file: **`project.yaml`**.

---

## Directory Tree

```text
my-song/
├── project.yaml                # Global settings, tempo, key, track order, controllers/scales
├── mixer/
│   ├── 00_master.yaml          # Channel 0 (Master) + FX chain
│   └── 01_drums.yaml           # Additional channels, sends, and FX chains
├── tracks/
│   └── 01_bass/
│       ├── track.yaml          # Track metadata, instrument (or preset), params, eldata, fx_chain
│       └── clips/
│           └── 01_verse.yaml   # MIDI clip, automation clip, sample clip, or pattern clip
├── presets/                    # Project-local reusable presets (*.preset.yaml)
├── samples/                    # Project-local audio files (.wav, .ogg, .flac)
├── blobs/                      # Extracted opaque plugin data (VST chunks, ZynAddSubFX XML)
├── .codepositor-ui.yaml        # Window positions/sizes (gitignored)
├── .codepositor-cache/         # Incremental project asset index (gitignored)
├── .gitignore
└── SKILL.md
```

---

## Root Manifest (`project.yaml`)

```yaml
format_version: 1
name: Midnight Pulse
bpm: 124
time_signature: "4/4"
key: "F# minor"          # Optional: enables non-blocking out-of-scale warnings in `validate`
master_volume: 100
master_pitch: 0          # Optional semitone transpose
tracks:
  - 01_kick
  - 02_bass
  - 03_lead
```

---

## Mixer Channels (`mixer/<nn>_<slug>.yaml`)

```yaml
index: 1
name: Drums Bus
volume: 0.92
muted: false
soloed: false
fx_chain:
  enabled: true
  effects:
    - name: compressor
      on: true
      wet: 1.0
sends:
  - { channel: 0, amount: 1.0 }
```

---

## Tracks (`tracks/<slug>/track.yaml`)

```yaml
name: Acid Bass
type: instrument             # instrument | sample | automation | pattern
preset: presets/acid.preset.yaml   # Optional: inherits instrument, params, eldata & fx_chain
instrument: lb302            # Required if not inherited from preset
vol: 95
pan: 0
mixer_channel: 1
base_note: A3
params:
  vcf_cut: 0.62
  vcf_res: 0.55
  vcf_dec: 0.45
fx_chain:
  enabled: true
  effects:
    - name: waveshaper
      on: true
      wet: 0.4
```

* Untouched default blocks (`eldata`, `arpeggiator`, `chordcreator`, `midiport`) are omitted automatically to keep files concise.
* Large opaque attributes (>256 chars) and huge nested XML subtrees (`ZynAddSubFX-data`) are automatically stored in `blobs/` and referenced via `{ blob: blobs/... }` or `xml_blob: blobs/...` while keeping all numeric/automatable controls directly editable in `track.yaml`.

---

## Clips (`tracks/<slug>/clips/<clip>.yaml`)

### Musical Notation Grammar
* **Positions (`position`, `at`)**:
  * 1-based `bar:beat` (`"1:1"`, `"1:1.5"`, `"2:3.25"`) or `bar:beat:sub` (`"1:2:3"`)
  * Bar offsets (`"4b"`), fractional note offsets (`"1/8"`, `"1/8."`, `"1/8t"`), or raw ticks (`"96t"`, `96`)
* **Durations (`length`, `len`)**:
  * Bars (`"4b"`, `"0.5b"`), note fractions (`"1/1"`, `"1/2"`, `"1/4"`, `"1/8"`, `"1/16"`, `"1/32"`, dotted `"1/8."`, triplet `"1/8t"`), `bars:beats` (`"1:2"`), or raw ticks (`"24t"`, `24`)
* **Pitches (`note`)**:
  * Standard pitch names (`C-1` .. `G9`, sharps `#`, flats `b`, e.g. `C4`, `F#3`, `Bb5`) or raw MIDI integer (`0..127`).

### MIDI Clip Example (with per-note `detune` curve)
```yaml
name: Bassline A
kind: midi
position: "1:1"
length: "2b"
notes:
  - { at: "1:1",   note: F#2, len: "1/8", vel: 110 }
  - { at: "1:1.5", note: F#2, len: "1/8", vel: 85 }
  - at: "1:3"
    note: A2
    len: "1/2"
    vel: 105
    pan: -10
    detune:
      - { at: "0",   semitones: 0.0 }
      - { at: "1/4", semitones: -3.0 }
```

### Automation Clip Example (Semantic Target IDs)
```yaml
name: Filter Sweep
kind: automation
position: "1:1"
length: "4b"
progression: linear          # discrete | linear | cubic
targets:
  - tracks/02_bass/instrumenttrack
points:
  - { at: "1:1", value: 0.2 }
  - { at: "4:4", value: 0.95 }
```

### Sample Clip Example
```yaml
name: Riser FX
kind: sample
position: "5:1"
length: "4b"
src: samples/riser.wav
```

---

## Reusable Presets (`*.preset.yaml`)

Stored in `<project>/presets/` (project scope) or `~/.local/share/codepositor/presets/` (global user library):

```yaml
name: Warm Sub 808
instrument: kicker
vol: 100
params:
  startfreq: 160
  endfreq: 44
  decay: 380
  dist: 0.25
fx_chain:
  enabled: true
  effects:
    - name: bassbooster
      on: true
      wet: 0.6
```
