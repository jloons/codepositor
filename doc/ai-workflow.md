# AI Agent Music Production Workflow

Codepositor is built so any coding agent (Claude Code, Gemini CLI, Codex, Cursor, Antigravity, etc.) can compose, arrange, design sounds, mix, and verify songs using only file edits and CLI commands—no MCP servers or custom GUI wrappers required.

---

## 1. Scaffolding & Agent Onboarding

Every new project created with `codepositor init my-song` includes a `SKILL.md` file in the project root. Point your coding agent at the project directory and it immediately knows:
* How the YAML files map to tracks, clips, mixer channels, and presets.
* How to query installed plugins, samples, and exact scales/chords before writing notes.
* How to validate, render partial slices, and analyze/compare audio in a closed loop.

---

## 2. Iterative Composition Loop

```text
inspect ─▶ search-assets / describe-plugin / theory ─▶ edit YAML ─▶ validate ─▶ render --bars ─▶ analyze / compare
```

1. **Situational awareness**: `codepositor inspect .` gives a full song map in a handful of tokens.
2. **Evidence-based sound selection**: Instead of guessing `kick02.ogg`, the agent searches the 3-tier acoustic index:
   ```bash
   codepositor search-assets --kind sample --category drums --query kick --sub-min 0.55 --decay-max 260
   ```
3. **Zero-error music theory**: `codepositor theory scale "F# minor" --octave 2-5` and `codepositor theory chord "F#m7"` eliminate semitone counting slips, while setting `key: "F# minor"` in `project.yaml` catches accidental out-of-scale notes during `codepositor validate .`.
4. **Live preview alongside `codepositor-studio`**: Keep `codepositor-studio` open while the agent edits files—granular live sync hot-reloads modified clips, tracks, and mixer channels in real time, and Git (`git diff`, `git checkout`) acts as musical version control and branching.

---

## 3. Closed-Loop FX & Timbre Matching (`compare`)

When you have a reference sample and want an existing preset + Piano Roll sequence to match its tone and effects:

```bash
# Render just the target track over bars 1-4
codepositor render . --bars 1-4 --tracks 02_lead -o /tmp/lead.wav

# Diff rendered audio against the reference
codepositor compare /tmp/lead.wav references/lead_ref.wav --ref-from 4s --ref-to 12s
```

The agent inspects the exact numeric deltas (`eq_diff_db`, `stereo_width_diff`, `tail_decay_diff_ms`, `crest_factor_diff_db`, `brightness_diff_hz`) and `hints`, adjusts `eldata` filter/envelope or `fx_chain` (EQ, ReverbSC, Delay, Compressor, StereoEnhancer, WaveShaper), re-renders, and re-compares until the sound locks in.

---

## 4. Working with External Stem-Separation Services (Level B)

Codepositor stays lean by keeping heavy deep-learning stem separation / polyphonic transcription (e.g., Demucs, Audio-Separator, Basic Pitch) out of the core binary. When an external service produces separated audio stems (`drums.wav`, `bass.wav`, `other.wav`) or `.mid` files:

```bash
# Extract rhythm, monophonic notes, or chord timeline from a specific time window of each stem
codepositor analyze-ref stems/drums.wav --from 16s --to 24s --role drums
codepositor analyze-ref stems/bass.wav  --from 16s --to 24s --role bass
codepositor analyze-ref stems/other.wav --from 16s --to 24s --role chords

# Match the closest factory/user/project timbre to a clean slice of each stem
codepositor match-assets stems/bass.wav  --from 16.0s --to 18.0s --kind sample
codepositor match-assets stems/drums.wav --from 16.0s --to 16.3s --kind sample --category drums

# Or import external MIDI output directly into a track clip
codepositor import-midi stems/melody.mid --track 03_lead --clip 01_hook
```
