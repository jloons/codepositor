# Codepositor

**Codepositor** is a code-first, AI-native Digital Audio Workstation (DAW) forked from [LMMS](https://lmms.io).

Instead of locking entire songs inside monolithic binary/XML files, Codepositor stores projects as clean, modular **YAML directory trees** (`project.yaml`, `tracks/`, `mixer/`, `presets/`, `samples/`). Both the desktop GUI (`codepositor-studio`) and external code editors or AI coding agents work directly on the same files with **granular bidirectional live sync**, backed by a rich headless CLI (`codepositor`) for validation, asset search, music theory, procedural synthesis, rendering, and acoustic verification.

---

## Key Features

* **Project-as-Code YAML Format**: Single root `project.yaml`, human/AI-readable musical notation (`C4`, `"2:1.5"`, `"1/8."`, per-note `detune` glide curves), stable semantic automation IDs, separate gitignored UI state (`.codepositor-ui.yaml`), and clean blob extraction (`blobs/`).
* **Dual Binaries (Coexists with LMMS)**:
  * `codepositor` — fast headless CLI (compact YAML output by default, `--json` optional).
  * `codepositor-studio` — Qt desktop DAW with granular live sync and isolated `~/.codepositorrc.xml` config.
* **Granular Live Sync (GUI ↔ Disk)**: Recursive `QFileSystemWatcher` with echo suppression, debounced auto-save, non-blocking diagnostics/conflict banners, and granular reconciliation that safely tears down dependent windows (including remote plugin GUIs such as ZynAddSubFX/VST, Piano Roll, and Automation Editor) when tracks or clips are deleted externally.
* **Built-In Sound Design & Verification Engine**:
  * **3-tier acoustic asset index** (`project` > `user` > `factory`) with `search-assets` and `match-assets`.
  * **Deterministic DSP analyzer** (`analyze`, `analyze-ref`, `compare`) with `--from`/`--to` time-window slicing, YIN monophonic pitch extraction, 3-band drum onset detection, chromagram chord detection, and actionable acoustic diffs for FX/EQ/reverb/stereo matching.
  * **Music theory helper** (`theory scale|chord`), **reusable presets** (`*.preset.yaml`), real-time formula synthesis (`xpressive`), and **offline procedural/floatbeat synthesis** (`codepositor synth`).
  * **Modern LMMS & MIDI import**: `codepositor import` (LMMS 1.2/1.3+ projects) and `codepositor import-midi`.

---

## Installation

### Option 1: Install via Zero Install (`0install`) — Recommended (Linux `x86_64` & `arm64`)

No root permissions and no FUSE required (works in desktop Linux, containers, and headless AI agent sandboxes):

```bash
# Install the CLI binary (`codepositor`)
0install add codepositor https://jloons.github.io/codepositor/codepositor.xml

# Install the desktop GUI (`codepositor-studio`)
0install add codepositor-studio --command=studio https://jloons.github.io/codepositor/codepositor.xml
```

Or run directly without installing:

```bash
0install run https://jloons.github.io/codepositor/codepositor.xml --help
0install run --command=studio https://jloons.github.io/codepositor/codepositor.xml
```

See [doc/0install.md](doc/0install.md) for details, updates, and release signing setup.

### Option 2: Run with Podman or Docker (Debian Multi-Stage Containers)

Clean Debian runtime images (no source code or build dependencies in the final image) with two variants (`cli` and `gui`, supporting automatic Wayland / X11 / headless detection) and automatic `~/Documents/codepositor/projects` (XDG Documents) workspace mounting:

```bash
# Build both codepositor:cli and codepositor:gui images
./containers/codepositor-container.sh build

# Auto-detect Wayland/X11/headless and launch (uses ~/Documents/codepositor/projects by default)
./containers/codepositor-container.sh run

# Or start a persistent shell to install and run any CLI AI agent inside the container
./containers/codepositor-container.sh shell --name codepositor-agent --keep
```

See [doc/containers.md](doc/containers.md) for `--display wayland|x11`, `--dir`, audio passthrough, and Podman/Docker options.

### Option 3: Build from Source

Install the standard LMMS dependencies plus `libyaml-cpp-dev` (YAML support is required; CMake falls back to `FetchContent` if not installed system-wide):

```bash
git clone --recurse-submodules https://github.com/jloons/codepositor.git
cd codepositor
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j$(nproc)
ctest --test-dir build/tests --output-on-failure
```

This builds both `build/codepositor` and `build/codepositor-studio`.

---

## Quickstart

```bash
# 1. Create a new project directory (includes project.yaml, starter track, .gitignore & SKILL.md)
codepositor init my-track --name "Midnight Pulse"

# 2. Inspect project structure and discover sounds
codepositor inspect my-track
codepositor search-assets --kind sample --category drums --query kick
codepositor theory scale "C minor" --octave 3-5

# 3. Validate granularly and render audio ("build")
codepositor validate my-track
codepositor render my-track --bars 1-2 -o /tmp/preview.wav
codepositor analyze /tmp/preview.wav

# 4. Open in the desktop GUI (with live bidirectional YAML sync)
codepositor open my-track
```

---

## Documentation

* [Architecture Overview](doc/architecture.md) — Project-as-code design, 2-stage YAML compiler, granular reconciler, and 3-tier indexing.
* [YAML Project Format Reference](doc/project-format.md) — Schema for `project.yaml`, tracks, clips (`detune`), mixer channels, reusable presets, and blobs.
* [CLI Reference](doc/cli-reference.md) — Complete `codepositor` subcommand guide and output formats.
* [AI Agent Workflow Guide](doc/ai-workflow.md) — Composing with coding agents, closed-loop `compare` FX matching, and integrating external stem-separation services.
* [Sound Design & Procedural Synthesis](doc/sound-design.md) — Reusable `.preset.yaml` libraries, `xpressive` formula synths, `codepositor synth`, and Faust → LV2.
* [Zero Install (`0install`) Guide](doc/0install.md) — Installing, updating, and publishing signed Linux `x86_64`/`arm64` feeds.
* [Podman & Docker Containers Guide](doc/containers.md) — Multi-stage Debian `cli` / `gui` images, Wayland/X11 auto-detection, and running AI CLI agents inside containers.

---

## License & Attribution

Codepositor is licensed under the **GNU General Public License v2.0 or later** ([LICENSE.txt](LICENSE.txt)).

Codepositor is proudly forked from **LMMS** (https://lmms.io). Full upstream credits and copyright notices are preserved in [doc/AUTHORS](doc/AUTHORS) and [doc/CONTRIBUTORS](doc/CONTRIBUTORS).
