#!/usr/bin/env bash
# entrypoint.sh - Runtime entrypoint for Codepositor containers (Wayland / X11 / headless auto-detection)
set -euo pipefail

detect_display_mode() {
	local requested="${CODEPOSITOR_DISPLAY:-auto}"
	case "${requested}" in
		wayland|x11|headless)
			echo "${requested}"
			return 0
			;;
		auto|"")
			if [[ -n "${WAYLAND_DISPLAY:-}" && -n "${XDG_RUNTIME_DIR:-}" && -S "${XDG_RUNTIME_DIR}/${WAYLAND_DISPLAY}" ]]; then
				echo "wayland"
			elif [[ -n "${DISPLAY:-}" ]]; then
				echo "x11"
			else
				echo "headless"
			fi
			return 0
			;;
		*)
			echo "Warning: unknown CODEPOSITOR_DISPLAY='${requested}', falling back to headless." >&2
			echo "headless"
			return 0
			;;
	esac
}

DISPLAY_MODE="$(detect_display_mode)"

case "${DISPLAY_MODE}" in
	wayland)
		export QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-wayland;xcb}"
		;;
	x11)
		export QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-xcb}"
		;;
	headless)
		export QT_QPA_PLATFORM="offscreen"
		;;
esac

# If arguments were passed, execute them directly (shell, codepositor subcommand, or studio)
if [[ $# -gt 0 ]]; then
	case "$1" in
		bash|sh|/bin/bash|/bin/sh|codepositor|codepositor-studio)
			exec "$@"
			;;
		*)
			exec codepositor "$@"
			;;
	esac
fi

# No arguments: launch GUI if available and graphical display detected, otherwise CLI help
if [[ "${CODEPOSITOR_VARIANT:-cli}" == "gui" && "${DISPLAY_MODE}" != "headless" && -x /usr/bin/codepositor-studio ]]; then
	if [[ -f /workspace/project.yaml ]]; then
		exec codepositor-studio /workspace/project.yaml
	fi
	exec codepositor-studio
fi

exec codepositor --help
