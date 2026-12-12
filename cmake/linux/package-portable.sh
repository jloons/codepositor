#!/usr/bin/env bash
# package-portable.sh - Build a self-contained FUSE-free .tar.xz AppDir bundle for 0install (Linux)
set -euo pipefail

if [[ $# -lt 4 ]]; then
	echo "Usage: $0 <build-dir> <output-dir> <version> <arch>" >&2
	echo "Example: $0 build dist 0.1.0 x86_64" >&2
	exit 1
fi

BUILD_DIR="$1"
OUT_DIR="$2"
VERSION="$3"
ARCH="$4"

BUNDLE_NAME="codepositor-${VERSION}-linux-${ARCH}"
STAGE_DIR="$(mktemp -d)"
trap 'rm -rf "${STAGE_DIR}"' EXIT

APPDIR="${STAGE_DIR}/${BUNDLE_NAME}"
mkdir -p "${APPDIR}" "${OUT_DIR}"

echo "Installing Codepositor into staging AppDir..."
DESTDIR="${APPDIR}" cmake --install "${BUILD_DIR}" --prefix /usr

# Precompute factory acoustic asset index if CLI binary is executable on this host
if [[ -x "${APPDIR}/usr/bin/codepositor" ]]; then
	echo "Generating precomputed factory asset index..."
	mkdir -p "${APPDIR}/usr/share/codepositor/index"
	CODEPOSITOR_DATA_DIR="${APPDIR}/usr/share/codepositor" \
	CODEPOSITOR_PLUGIN_DIR="${APPDIR}/usr/lib/codepositor" \
	QT_QPA_PLATFORM=offscreen \
		"${APPDIR}/usr/bin/codepositor" index \
		--factory-out "${APPDIR}/usr/share/codepositor/index/factory-assets.yaml" || true
fi

# Bundle non-core shared libraries alongside binaries for portability across Linux distros
LIB_DEST="${APPDIR}/usr/lib"
mkdir -p "${LIB_DEST}"

copy_deps() {
	local target="$1"
	ldd "${target}" 2>/dev/null | awk '/=> \// { print $3 }' | while read -r lib; do
		local base
		base="$(basename "${lib}")"
		# Skip core glibc/kernel/X11/OpenGL runtime libs that must match the host system
		case "${base}" in
			libc.so.*|libm.so.*|libdl.so.*|librt.so.*|libpthread.so.*|ld-linux*.so.*|\
			libgcc_s.so.*|libstdc++.so.*|libGL*.so.*|libEGL*.so.*|libdrm*.so.*|\
			libX11*.so.*|libxcb*.so.*|libasound.so.*|libwayland*.so.*)
				continue
				;;
		esac
		if [[ -f "${lib}" && ! -f "${LIB_DEST}/${base}" ]]; then
			cp -L "${lib}" "${LIB_DEST}/${base}"
		fi
	done
}

copy_deps "${APPDIR}/usr/bin/codepositor"
copy_deps "${APPDIR}/usr/bin/codepositor-studio"

if [[ -d "${APPDIR}/usr/lib/codepositor" ]]; then
	find "${APPDIR}/usr/lib/codepositor" -maxdepth 2 -name '*.so' -type f | while read -r plugin; do
		copy_deps "${plugin}"
	done
fi

# Copy essential Qt platform, Wayland/XCB, style & image plugins when present
if command -v qmake >/dev/null 2>&1; then
	QT_PLUGINS="$(qmake -query QT_INSTALL_PLUGINS)"
	for pdir in platforms xcbglintegrations wayland-shell-integration \
		wayland-graphics-integration-client wayland-decoration-client \
		imageformats iconengines styles; do
		if [[ -d "${QT_PLUGINS}/${pdir}" ]]; then
			mkdir -p "${APPDIR}/usr/plugins/${pdir}"
			cp -a "${QT_PLUGINS}/${pdir}/." "${APPDIR}/usr/plugins/${pdir}/"
		fi
	done
fi

# Bundle dependencies of copied Qt plugins (e.g. libQt5XcbQpa, libQt5WaylandClient, libQt5DBus)
if [[ -d "${APPDIR}/usr/plugins" ]]; then
	find "${APPDIR}/usr/plugins" -name '*.so*' -type f | while read -r qplug; do
		copy_deps "${qplug}"
	done
fi

# Second pass over bundled shared libraries so transitive Qt/audio deps are self-contained
find "${LIB_DEST}" -maxdepth 1 -name '*.so*' -type f | while read -r blib; do
	copy_deps "${blib}"
done

# Pin Qt's plugin lookup exclusively to the bundled AppDir plugins so host Qt versions cannot be mixed
cat > "${APPDIR}/usr/bin/qt.conf" <<'EOF'
[Paths]
Prefix = ..
Plugins = plugins
EOF

# Create clean wrapper launchers so LD_LIBRARY_PATH, QT_PLUGIN_PATH, and data/plugin paths resolve portably
mkdir -p "${APPDIR}/bin"

cat > "${APPDIR}/bin/codepositor" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export LD_LIBRARY_PATH="${ROOT}/usr/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
export QT_PLUGIN_PATH="${ROOT}/usr/plugins"
unset QT_QPA_PLATFORMTHEME QT_STYLE_OVERRIDE
export CODEPOSITOR_DATA_DIR="${ROOT}/usr/share/codepositor"
export CODEPOSITOR_PLUGIN_DIR="${ROOT}/usr/lib/codepositor"
exec "${ROOT}/usr/bin/codepositor" "$@"
EOF

cat > "${APPDIR}/bin/codepositor-studio" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export LD_LIBRARY_PATH="${ROOT}/usr/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
export QT_PLUGIN_PATH="${ROOT}/usr/plugins"
unset QT_QPA_PLATFORMTHEME QT_STYLE_OVERRIDE
export CODEPOSITOR_DATA_DIR="${ROOT}/usr/share/codepositor"
export CODEPOSITOR_PLUGIN_DIR="${ROOT}/usr/lib/codepositor"
exec "${ROOT}/usr/bin/codepositor-studio" "$@"
EOF

chmod +x "${APPDIR}/bin/codepositor" "${APPDIR}/bin/codepositor-studio"

ARCHIVE="${OUT_DIR}/${BUNDLE_NAME}.tar.xz"
echo "Creating ${ARCHIVE}..."
tar -C "${STAGE_DIR}" -cJf "${ARCHIVE}" "${BUNDLE_NAME}"
echo "Created ${ARCHIVE}"
