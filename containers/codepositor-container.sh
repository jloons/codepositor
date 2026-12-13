#!/usr/bin/env bash
# codepositor-container.sh - Build and launch Codepositor Podman/Docker containers
#
# Features:
#   - Supports both Podman and Docker (auto-detected, overridable via --engine)
#   - Two clean multi-stage Debian images: `cli` (headless) and `gui` (CLI + Studio)
#   - Automatic display detection (Wayland / X11 / headless) with manual override (--display)
#   - Falls back to CLI variant automatically when no graphical environment is detected
#   - Auto-creates and mounts XDG Documents/codepositor/projects (fallback: $HOME/Documents/codepositor/projects) as /workspace when --dir is omitted
#   - Supports interactive shell (--shell) and persistent containers (--name / --keep)
#     so users can install and run any CLI AI agent inside the container

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
CONTAINERFILE="${SCRIPT_DIR}/Containerfile"

ENGINE="${CONTAINER_ENGINE:-auto}"
IMAGE_PREFIX="${CODEPOSITOR_IMAGE_PREFIX:-codepositor}"
VARIANT="auto"
DISPLAY_OPT="auto"
AUDIO_OPT="auto"
PROJECTS_DIR=""
CONTAINER_NAME=""
KEEP_CONTAINER=0
SHELL_MODE=0
DRY_RUN=0
NO_CACHE=0

usage() {
	cat <<'EOF'
Usage:
  codepositor-container.sh build [options...]
  codepositor-container.sh run [options...] [-- <command-or-args...>]
  codepositor-container.sh shell [options...]

Subcommands:
  build                      Build Debian multi-stage container image(s)
  run                        Run a Codepositor container (default if omitted)
  shell                      Start an interactive bash shell inside the container
                             (ideal for installing and running CLI AI agents)

Options:
  --variant <auto|cli|gui|all>
                             Image variant. For `build`: cli, gui, or all (default: all).
                             For `run`/`shell`: auto detects graphical display (gui if Wayland/X11,
                             otherwise cli).
  --display <auto|wayland|x11|headless>
                             Display backend for GUI variant (default: auto).
  --audio <auto|pulse|pipewire|alsa|none>
                             Audio passthrough mode for GUI (default: auto).
  -d, --dir <path>           Host directory mounted as /workspace.
                             Default: $(xdg-user-dir DOCUMENTS)/codepositor/projects
                             (fallback: $HOME/Documents/codepositor/projects, created automatically).
  --engine <auto|podman|docker>
                             Container runtime to use (default: auto).
  --image-prefix <name>      Image repository prefix (default: codepositor).
  --name <name>              Assign a container name (reuses existing stopped container
                             when combined with --keep).
  --keep                     Keep container after exit instead of passing --rm
                             (preserves installed CLI agents inside the container).
  --shell                    Start an interactive bash shell inside the container.
  --no-cache                 Disable container layer cache during `build`.
  --dry-run                  Print the resolved podman/docker command without executing it.
  -h, --help                 Show this help message and exit.

Examples:
  # Build both clean Debian images (codepositor:cli and codepositor:gui)
  ./containers/codepositor-container.sh build

  # Auto-detect Wayland/X11/headless and launch using ~/Documents/codepositor/projects
  ./containers/codepositor-container.sh run

  # Force X11 or Wayland explicitly on a specific project directory
  ./containers/codepositor-container.sh run --display wayland --dir ~/music/my-song
  ./containers/codepositor-container.sh run --display x11 --dir ~/music/my-song

  # Run a one-off CLI command headlessly
  ./containers/codepositor-container.sh run --variant cli -- init /workspace/demo

  # Open a persistent container shell where you can install/run any CLI AI agent
  ./containers/codepositor-container.sh shell --name codepositor-dev --keep
EOF
}

detect_engine() {
	if [[ "${ENGINE}" != "auto" ]]; then
		if ! command -v "${ENGINE}" >/dev/null 2>&1; then
			echo "Error: requested container engine '${ENGINE}' not found in PATH." >&2
			exit 1
		fi
		echo "${ENGINE}"
		return 0
	fi
	if command -v podman >/dev/null 2>&1; then
		echo "podman"
	elif command -v docker >/dev/null 2>&1; then
		echo "docker"
	else
		echo "Error: neither 'podman' nor 'docker' was found in PATH." >&2
		exit 1
	fi
}

detect_host_display() {
	if [[ "${DISPLAY_OPT}" != "auto" ]]; then
		echo "${DISPLAY_OPT}"
		return 0
	fi
	if [[ -n "${WAYLAND_DISPLAY:-}" && -n "${XDG_RUNTIME_DIR:-}" && -S "${XDG_RUNTIME_DIR}/${WAYLAND_DISPLAY}" ]]; then
		echo "wayland"
	elif [[ -n "${DISPLAY:-}" ]]; then
		echo "x11"
	else
		echo "headless"
	fi
}

default_projects_dir() {
	local docs_dir=""
	if command -v xdg-user-dir >/dev/null 2>&1; then
		docs_dir="$(xdg-user-dir DOCUMENTS 2>/dev/null || true)"
	fi
	if [[ -n "${docs_dir}" && "${docs_dir}" != "${HOME}" ]]; then
		echo "${docs_dir}/codepositor/projects"
	else
		echo "${HOME}/Documents/codepositor/projects"
	fi
}

selinux_suffix() {
	if command -v getenforce >/dev/null 2>&1 && [[ "$(getenforce 2>/dev/null || true)" == "Enforcing" ]]; then
		echo ":z"
	else
		echo ""
	fi
}

run_or_echo() {
	if [[ "${DRY_RUN}" -eq 1 ]]; then
		printf '%q ' "$@"
		printf '\n'
	else
		exec "$@"
	fi
}

exec_or_echo() {
	if [[ "${DRY_RUN}" -eq 1 ]]; then
		printf '%q ' "$@"
		printf '\n'
	else
		"$@"
	fi
}

ensure_submodules() {
	if [[ "${DRY_RUN}" -eq 1 || ! -e "${REPO_ROOT}/.git" ]] || ! command -v git >/dev/null 2>&1; then
		return 0
	fi
	local -a required_subs=(
		src/3rdparty/ringbuffer
		src/3rdparty/hiir/hiir
		src/3rdparty/weakjack/weakjack
		plugins/Xpressive/exprtk
		plugins/MidiImport/portsmf
	)
	local -a missing=()
	local sub
	for sub in "${required_subs[@]}"; do
		if [[ ! -d "${REPO_ROOT}/${sub}" ]] || [[ -z "$(ls -A "${REPO_ROOT}/${sub}" 2>/dev/null)" ]]; then
			missing+=("${sub}")
		fi
	done
	if [[ ${#missing[@]} -gt 0 ]]; then
		echo "Initializing required git submodules: ${missing[*]}" >&2
		git -C "${REPO_ROOT}" submodule update --init --depth 1 "${missing[@]}"
	fi
}

cmd_build() {
	local rt
	rt="$(detect_engine)"
	local target="${VARIANT}"
	if [[ "${target}" == "auto" ]]; then
		target="all"
	fi

	ensure_submodules

	local -a build_flags=(-f "${CONTAINERFILE}")
	if [[ "${NO_CACHE}" -eq 1 ]]; then
		build_flags+=(--no-cache)
	fi

	if [[ -e "${REPO_ROOT}/.git" ]] && command -v git >/dev/null 2>&1; then
		local ver
		ver="$(git -C "${REPO_ROOT}" describe --tags --abbrev=0 2>/dev/null || true)"
		ver="${ver#v}"
		if [[ -n "${ver}" ]]; then
			build_flags+=(--build-arg "CODEPOSITOR_VERSION=${ver}")
		fi
	fi

	case "${target}" in
		cli)
			exec_or_echo "${rt}" build "${build_flags[@]}" --target cli -t "${IMAGE_PREFIX}:cli" "${REPO_ROOT}"
			;;
		gui)
			exec_or_echo "${rt}" build "${build_flags[@]}" --target gui -t "${IMAGE_PREFIX}:gui" "${REPO_ROOT}"
			;;
		all)
			exec_or_echo "${rt}" build "${build_flags[@]}" --target cli -t "${IMAGE_PREFIX}:cli" "${REPO_ROOT}"
			exec_or_echo "${rt}" build "${build_flags[@]}" --target gui -t "${IMAGE_PREFIX}:gui" "${REPO_ROOT}"
			;;
		*)
			echo "Error: invalid build variant '${target}' (expected cli, gui, or all)." >&2
			exit 1
			;;
	esac
}

cmd_run() {
	local -a pass_args=("$@")
	local rt
	rt="$(detect_engine)"

	local display_mode
	display_mode="$(detect_host_display)"

	local resolved_variant="${VARIANT}"
	if [[ "${resolved_variant}" == "auto" ]]; then
		if [[ "${display_mode}" == "headless" ]]; then
			resolved_variant="cli"
		else
			resolved_variant="gui"
		fi
	fi

	if [[ "${resolved_variant}" != "cli" && "${resolved_variant}" != "gui" ]]; then
		echo "Error: invalid run variant '${resolved_variant}' (expected auto, cli, or gui)." >&2
		exit 1
	fi

	if [[ "${resolved_variant}" == "cli" ]]; then
		display_mode="headless"
	fi

	# Default host projects directory: matches Qt QStandardPaths::DocumentsLocation + /codepositor/projects
	if [[ -z "${PROJECTS_DIR}" ]]; then
		PROJECTS_DIR="$(default_projects_dir)"
	fi
	if [[ "${DRY_RUN}" -eq 0 ]]; then
		mkdir -p "${PROJECTS_DIR}"
	fi

	# Reuse an existing persistent named container if already created
	if [[ -n "${CONTAINER_NAME}" && "${KEEP_CONTAINER}" -eq 1 && "${DRY_RUN}" -eq 0 ]]; then
		if "${rt}" container exists "${CONTAINER_NAME}" >/dev/null 2>&1 \
			|| "${rt}" ps -a --format '{{.Names}}' 2>/dev/null | grep -qx "${CONTAINER_NAME}"; then
			echo "Starting existing container '${CONTAINER_NAME}'..." >&2
			if [[ "${SHELL_MODE}" -eq 1 ]]; then
				"${rt}" start "${CONTAINER_NAME}" >/dev/null
				exec "${rt}" exec -it "${CONTAINER_NAME}" bash
			else
				exec "${rt}" start -ai "${CONTAINER_NAME}"
			fi
		fi
	fi

	local zopt
	zopt="$(selinux_suffix)"

	local -a cmd=("${rt}" run)
	if [[ "${KEEP_CONTAINER}" -eq 0 ]]; then
		cmd+=(--rm)
	fi
	if [[ -n "${CONTAINER_NAME}" ]]; then
		cmd+=(--name "${CONTAINER_NAME}")
	fi

	# Interactive TTY when attached to a terminal or in shell mode
	if [[ "${SHELL_MODE}" -eq 1 || -t 0 ]]; then
		cmd+=(-it)
	fi

	# Preserve host user ownership on mounted /workspace files
	if [[ "${rt}" == "podman" ]]; then
		cmd+=(--userns=keep-id)
	else
		cmd+=(-u "$(id -u):$(id -g)" -e "HOME=/home/codepositor")
	fi

	# Mount projects directory as /workspace
	cmd+=(-v "${PROJECTS_DIR}:/workspace${zopt}" -w /workspace)
	cmd+=(-e "CODEPOSITOR_DISPLAY=${display_mode}")

	# Configure display passthrough (Wayland or X11)
	if [[ "${resolved_variant}" == "gui" && "${display_mode}" == "wayland" ]]; then
		local runtime_dir="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
		local wl_sock="${WAYLAND_DISPLAY:-wayland-0}"
		if [[ ! -S "${runtime_dir}/${wl_sock}" && "${DRY_RUN}" -eq 0 ]]; then
			echo "Error: Wayland socket '${runtime_dir}/${wl_sock}' not found." >&2
			exit 1
		fi
		local qt_platform="wayland;xcb"
		if [[ "${DISPLAY_OPT}" == "wayland" ]]; then
			qt_platform="wayland"
		fi
		cmd+=(
			-e "XDG_RUNTIME_DIR=/tmp/runtime-dir"
			-e "WAYLAND_DISPLAY=${wl_sock}"
			-e "QT_QPA_PLATFORM=${qt_platform}"
			-v "${runtime_dir}/${wl_sock}:/tmp/runtime-dir/${wl_sock}"
		)
	elif [[ "${resolved_variant}" == "gui" && "${display_mode}" == "x11" ]]; then
		local x_disp="${DISPLAY:-:0}"
		cmd+=(
			-e "DISPLAY=${x_disp}"
			-e "QT_QPA_PLATFORM=xcb"
			-v "/tmp/.X11-unix:/tmp/.X11-unix:rw"
		)
		if [[ -n "${XAUTHORITY:-}" && -f "${XAUTHORITY}" ]]; then
			cmd+=(-e "XAUTHORITY=/tmp/.Xauthority" -v "${XAUTHORITY}:/tmp/.Xauthority:ro")
		elif [[ -f "${HOME}/.Xauthority" ]]; then
			cmd+=(-e "XAUTHORITY=/tmp/.Xauthority" -v "${HOME}/.Xauthority:/tmp/.Xauthority:ro")
		fi
	fi

	# Configure audio passthrough in GUI mode
	if [[ "${resolved_variant}" == "gui" && "${AUDIO_OPT}" != "none" ]]; then
		local runtime_dir="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
		if [[ ("${AUDIO_OPT}" == "auto" || "${AUDIO_OPT}" == "pulse") && -S "${runtime_dir}/pulse/native" ]]; then
			cmd+=(
				-e "PULSE_SERVER=unix:/tmp/pulse-native"
				-v "${runtime_dir}/pulse/native:/tmp/pulse-native"
			)
		elif [[ ("${AUDIO_OPT}" == "auto" || "${AUDIO_OPT}" == "pipewire") && -S "${runtime_dir}/pipewire-0" ]]; then
			cmd+=(
				-e "XDG_RUNTIME_DIR=/tmp/runtime-dir"
				-v "${runtime_dir}/pipewire-0:/tmp/runtime-dir/pipewire-0"
			)
		elif [[ ("${AUDIO_OPT}" == "auto" || "${AUDIO_OPT}" == "alsa") && -d /dev/snd ]]; then
			cmd+=(--device /dev/snd)
		fi
	fi

	cmd+=("${IMAGE_PREFIX}:${resolved_variant}")

	if [[ "${SHELL_MODE}" -eq 1 ]]; then
		cmd+=(bash)
	elif [[ ${#pass_args[@]} -gt 0 ]]; then
		cmd+=("${pass_args[@]}")
	fi

	run_or_echo "${cmd[@]}"
}

# Parse top-level subcommand and flags
SUBCMD="run"
if [[ $# -gt 0 ]]; then
	case "$1" in
		build|run|shell)
			SUBCMD="$1"
			shift
			;;
		-h|--help)
			usage
			exit 0
			;;
	esac
fi

if [[ "${SUBCMD}" == "shell" ]]; then
	SHELL_MODE=1
	SUBCMD="run"
fi

PASS_ARGS=()
while [[ $# -gt 0 ]]; do
	case "$1" in
		--variant)
			VARIANT="$2"
			shift 2
			;;
		--display)
			DISPLAY_OPT="$2"
			shift 2
			;;
		--audio)
			AUDIO_OPT="$2"
			shift 2
			;;
		-d|--dir)
			PROJECTS_DIR="$2"
			shift 2
			;;
		--engine)
			ENGINE="$2"
			shift 2
			;;
		--image-prefix)
			IMAGE_PREFIX="$2"
			shift 2
			;;
		--name)
			CONTAINER_NAME="$2"
			shift 2
			;;
		--keep)
			KEEP_CONTAINER=1
			shift
			;;
		--shell)
			SHELL_MODE=1
			shift
			;;
		--no-cache)
			NO_CACHE=1
			shift
			;;
		--dry-run)
			DRY_RUN=1
			shift
			;;
		-h|--help)
			usage
			exit 0
			;;
		--)
			shift
			PASS_ARGS+=("$@")
			break
			;;
		*)
			PASS_ARGS+=("$1")
			shift
			;;
	esac
done

case "${SUBCMD}" in
	build)
		cmd_build
		;;
	run)
		cmd_run "${PASS_ARGS[@]}"
		;;
esac
