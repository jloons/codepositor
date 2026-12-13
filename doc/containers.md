# Running Codepositor with Podman or Docker

As an alternative to `0install` or host compilation, Codepositor provides a clean, multi-stage **Debian (`debian:trixie-slim`)** container setup in `containers/` compatible with both **Podman** and **Docker**.

* **Zero source code or build dependencies in final images**: Stage 1 (`builder`) compiles and installs binaries, plugins, and the precomputed factory asset index; final runtime stages (`cli` and `gui`) copy only compiled artifacts and runtime libraries.
* **Two variants**:
  * `codepositor:cli` — minimal headless runtime containing only `codepositor` CLI, plugins, factory data, `git`, `curl`, and `bash`.
  * `codepositor:gui` — full runtime containing both `codepositor` CLI and `codepositor-studio` GUI with both **Wayland** and **X11** Qt platform backends.
* **Automatic environment detection**: `containers/codepositor-container.sh` detects Wayland, X11, or headless environments automatically (defaulting to the `cli` variant when no graphical session is present) while letting you override `--display wayland|x11|headless` explicitly.
* **Automatic project workspace volume**: if `--dir` is omitted, `$(xdg-user-dir DOCUMENTS)/codepositor/projects` (fallback: `$HOME/Documents/codepositor/projects`, matching native/0install Codepositor) is automatically created and mounted at `/workspace` with host UID ownership preserved.
* **Ready for CLI AI agents**: start a persistent container shell (`shell --name ... --keep`) and install any CLI coding agent (Claude Code, Gemini CLI, Codex, etc.) right inside the container alongside `codepositor`.

---

## 1. Build the Images

```bash
# Build both variants (codepositor:cli and codepositor:gui) using auto-detected Podman or Docker
./containers/codepositor-container.sh build

# Build only one variant or force a specific engine
./containers/codepositor-container.sh build --variant cli --engine podman
./containers/codepositor-container.sh build --variant gui --engine docker
```

Or build directly without the wrapper script:

```bash
podman build -f containers/Containerfile --target cli -t codepositor:cli .
podman build -f containers/Containerfile --target gui -t codepositor:gui .
```

---

## 2. Launch Containers

### Auto-Detect Graphical Session vs. Headless CLI
```bash
# Wayland/X11 detected -> launches codepositor:gui (codepositor-studio)
# No graphical display  -> launches codepositor:cli
# Mounts ~/Documents/codepositor/projects (or XDG Documents) -> /workspace by default
./containers/codepositor-container.sh run
```

### Explicit Display Backend & Custom Project Directory
```bash
# Force Wayland on a specific project folder
./containers/codepositor-container.sh run --display wayland --dir ~/music/my-song

# Force X11 on a specific project folder
./containers/codepositor-container.sh run --display x11 --dir ~/music/my-song

# Run headless CLI subcommands
./containers/codepositor-container.sh run --variant cli -- init /workspace/demo
./containers/codepositor-container.sh run --variant cli -- validate /workspace/demo
./containers/codepositor-container.sh run --variant cli -- render /workspace/demo -o /workspace/demo/dist/song.wav
```

> **Note for X11 users on Docker**: if your X server blocks local container connections, run `xhost +local:` on the host before launching X11 mode (not usually needed on Wayland).

---

## 3. Running CLI AI Agents Inside the Container

Start a persistent interactive shell so any CLI AI agent or toolchain you install stays available across sessions while editing projects in `~/Documents/codepositor/projects` (`/workspace`):

```bash
./containers/codepositor-container.sh shell --name codepositor-agent --keep
```

Inside the container:
```bash
codepositor init /workspace/new-song
cd /workspace/new-song
# Install or invoke your preferred CLI AI agent here; both the agent and `codepositor`
# share /workspace directly, and if launched with --variant gui you can also open
# `codepositor-studio /workspace/new-song &` for live bidirectional YAML sync!
```

To preview the exact `podman` or `docker` command without running it, pass `--dry-run`.
