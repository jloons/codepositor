# Sound Design, Reusable Presets & Procedural Synthesis

Codepositor gives humans and AI agents three native ways to author custom, reusable sounds—at either **project scope** (`presets/`, `samples/`) or **global library scope** (`~/.local/share/codepositor/`).

---

## 1. Reusable YAML Presets (`*.preset.yaml`)

Any instrument track (synthesizer parameters, envelopes/LFOs/filter, arpeggiator, and FX chain) can be saved as a standalone preset:

```bash
# Save to project-local presets/warm_lead.preset.yaml
codepositor preset save 02_lead "Warm Lead"

# Save directly into the global user library (reusable across all projects)
codepositor preset save 02_lead "Warm Lead" --global

# Promote an existing project preset to the global user library
codepositor preset install presets/warm_lead.preset.yaml
```

Use a preset in any `track.yaml` and override individual parameters cleanly:

```yaml
name: Chorus Lead
type: instrument
preset: warm_lead.preset.yaml
vol: 90
params:
  fcut: 4200
```

---

## 2. Real-Time Formula Synthesis (`xpressive`)

Codepositor includes LMMS's built-in **`xpressive`** mathematical expression synthesizer. AI agents can write polyphonic, MIDI-playable floatbeat/DSP formulas directly inside `track.yaml` or a `.preset.yaml`:

```yaml
name: FM Bell
type: instrument
instrument: xpressive
vol: 80
params:
  o1: "sinew(t*f + 0.6*exp(-5*t)*sinew(3*t*f)) * exp(-2.5*t)"
  o2: "sinew(t*f*1.004 + 0.6*exp(-5*t)*sinew(3*t*f)) * exp(-2.5*t)"
```

Variables available in `xpressive`: `t` (note time in seconds), `f` (note frequency in Hz), `rel` (time since release), `A1`/`A2`/`A3` (automatable parameter knobs), and custom waveforms `W1`/`W2`/`W3`.

---

## 3. Procedural WAV Sample Synthesis (`codepositor synth`)

For custom one-shots, percussion, sub kicks, risers, or Dollchan-style floatbeat/bytebeat textures, `codepositor synth` evaluates mathematical expressions directly to 16-bit stereo WAV files with zero external dependencies:

```bash
# Punchy synthesized 808 kick into project samples/
codepositor synth "sin(tau*(150*exp(-24*t)+46)*t)*env(0.002,0.22)" \
  -o samples/kick_808.wav --duration 0.5

# Metallic FM hi-hat using deterministic noise + high-frequency ring mod
codepositor synth "(0.6*noise() + 0.4*squarew(6400*t)*squarew(9100*t))*env(0.001,0.045)" \
  -o samples/hat_tight.wav --duration 0.15

# Classic bytebeat texture (stereo with independent right channel)
codepositor synth "((i>>6)|(i>>2))&(i>>4)" --expr-r "((i>>6)|(i>>3))&(i>>5)" \
  --bytebeat -o samples/bytebeat_loop.wav --duration 2.0
```

### Supported Variables & Functions
* **Variables**: `t` (seconds), `i` (sample index), `sr` (sample rate), `dur` (duration), `f` (base Hz via `--freq`), `pi`, `tau`.
* **Operators**: `+`, `-`, `*`, `/`, `%`, `^` (power), bitwise `&`, `|`, `xor`, `<<`, `>>`, ternary `cond ? a : b`, comparisons.
* **Functions**: `sin`, `cos`, `tan`, `tanh`, `atan`, `exp`, `log`, `sqrt`, `abs`, `floor`, `ceil`, `min`, `max`, `clamp`, `mod`, `pow`, `sinew`, `saww`, `squarew`, `trianglew`, `noise()`, `env(attack, decay)`, `bytebeat(x)`.

---

## 4. Extending with External DSP Languages (Faust → LV2)

Because Codepositor natively discovers and loads **LV2** and **LADSPA** plugins (and introspects all their ports via `codepositor describe-plugin`), users or agents who install [Faust](https://faust.grame.fr) externally can compile `.dsp` programs to LV2 plugins (`faust2lv2`) and use them immediately inside `track.yaml` or `mixer/*.yaml`.
