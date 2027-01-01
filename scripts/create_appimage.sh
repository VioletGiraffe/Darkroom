#!/bin/sh

# Packages the already-built release binaries into one distributable AppImage per app; building them is the caller's job.
# Run from the repository root: ./scripts/create_appimage.sh <Qt install dir>
# Downloads the continuous builds of linuxdeploy and its Qt plugin into build/appimage-tools/ unless already there.

set -eu

MYSELF="$(basename "$0")"

if [ $# -ne 1 ]; then
	echo "Usage: ./scripts/${MYSELF} <Qt install dir>" >&2
	exit 1
fi

QT_DIR="$1"

APPS="Darkroom Quickroom"
TOOLS="build/appimage-tools"
APPDIR="build/AppDir"
METAINFO_DIR="build/metainfo"

# Every binary is checked before any is deployed, so a missing one fails before the first AppImage is made.
for app in ${APPS}; do
	if [ ! -x "bin/release/${app}" ]; then
		echo "${MYSELF}: bin/release/${app} not found - build the release configuration first" >&2
		exit 1
	fi
done

# The tools are named by `uname -m`; the AppImages say arm64, not aarch64
MACHINE="$(uname -m)"
case "${MACHINE}" in
	x86_64) ARCH_NAME="x86_64" ;;
	aarch64) ARCH_NAME="arm64" ;;
	*) echo "${MYSELF}: unsupported architecture ${MACHINE}" >&2; exit 1 ;;
esac

# The release date in the AppStream metadata
COMMIT_DATE="$(git log -1 --format=%cs)"

mkdir -p "${TOOLS}" "${METAINFO_DIR}"
for tool in linuxdeploy linuxdeploy-plugin-qt; do
	TOOL_FILE="${TOOLS}/${tool}-${MACHINE}.AppImage"
	if [ ! -x "${TOOL_FILE}" ]; then
		echo "${MYSELF}: downloading ${tool}"
		curl -fsSL -o "${TOOL_FILE}" "https://github.com/linuxdeploy/${tool}/releases/download/continuous/${tool}-${MACHINE}.AppImage"
		chmod +x "${TOOL_FILE}"
	fi
done

# The tools run without FUSE, which containers and CI runners lack
export APPIMAGE_EXTRACT_AND_RUN=1
export QMAKE="${QT_DIR}/bin/qmake"
export LD_LIBRARY_PATH="${QT_DIR}/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
# xcb is always deployed; Wayland also brings its shell integration and decoration plugins
EXTRA_PLATFORM_PLUGINS="$(find "${QT_DIR}/plugins/platforms" -name 'libqwayland*.so' -printf '%f;')"
export EXTRA_PLATFORM_PLUGINS
# Only this module deploys the Wayland graphics integration plugins: without them Qt has no OpenGL on Wayland, and QVideoWidget renders in software
export EXTRA_QT_MODULES='waylandcompositor'
# Never deployed:
#   libgst* - the Qt plugin deploys every multimedia backend, and GStreamer's is unused, FFmpeg being Qt's default; its plugin is
#             deleted after deployment
#   libva*  - VA-API comes from the host: a bundled libva looks for GPU drivers only under its build distro's paths;
#             this machine's copy is added below as a fallback for systems without libva
export LINUXDEPLOY_EXCLUDED_LIBRARIES='libgst*;libva*'
# appimagetool expects the AppStream metadata to be named after the desktop file, the AppStream standard after the application's id.
# CI validates the files left in METAINFO_DIR.
export LDAI_NO_APPSTREAM=1

# Qt Multimedia links libva, so without it the apps do not start
QT_MULTIMEDIA_LIB="${QT_DIR}/lib/libQt6Multimedia.so.6"
if [ ! -f "${QT_MULTIMEDIA_LIB}" ]; then
	echo "${MYSELF}: ${QT_MULTIMEDIA_LIB} not found" >&2
	exit 1
fi
LIBVA_LIBS="$(ldd "${QT_MULTIMEDIA_LIB}" | awk '$1 ~ /^libva/ { print $3 }')"
if [ -z "${LIBVA_LIBS}" ]; then
	echo "${MYSELF}: Qt Multimedia no longer links libva - remove the libva fallback" >&2
	exit 1
fi
for lib in ${LIBVA_LIBS}; do
	if [ ! -f "${lib}" ]; then
		echo "${MYSELF}: Qt Multimedia's libva libraries not found - install libva2 and libva-drm2" >&2
		exit 1
	fi
done

LINUXDEPLOY="${TOOLS}/linuxdeploy-${MACHINE}.AppImage"

for app in ${APPS}; do
	ID="$(echo "${app}" | tr '[:upper:]' '[:lower:]')"
	OUTPUT="${app}-${ARCH_NAME}.AppImage"
	METAINFO="io.github.violetgiraffe.${ID}.metainfo.xml"

	APP_VERSION="$(sed -n 's/^VERSION *= *\([0-9.]*\).*/\1/p' "${app}/${app}.pro")"
	if [ -z "${APP_VERSION}" ]; then
		echo "${MYSELF}: no version number in the VERSION line of ${app}/${app}.pro" >&2
		exit 1
	fi

	echo "${MYSELF}: deploying ${app} into ${APPDIR}"
	rm -rf "${APPDIR}"
	"${LINUXDEPLOY}" --appdir "${APPDIR}" --executable "bin/release/${app}" \
		--desktop-file "${app}/res/${ID}.desktop" --icon-file "${app}/res/${ID}.png" --plugin qt

	# The apps use neither QNetworkInformation nor TLS
	rm -rf "${APPDIR}/usr/plugins/networkinformation" "${APPDIR}/usr/plugins/tls"
	# See LINUXDEPLOY_EXCLUDED_LIBRARIES
	rm -f "${APPDIR}/usr/plugins/multimedia/libgstreamermediaplugin.so"

	# Outside usr/, which linuxdeploy scans to deploy dependencies; the AppRun wrapper, rebuilt by the next run, sources every hook
	mkdir -p "${APPDIR}/libva-fallback" "${APPDIR}/apprun-hooks"
	cp -L ${LIBVA_LIBS} "${APPDIR}/libva-fallback/"
	cp scripts/appimage-libva-hook.sh "${APPDIR}/apprun-hooks/libva-fallback.sh"

	mkdir -p "${APPDIR}/usr/share/doc/${ID}" "${APPDIR}/usr/share/metainfo"
	cp LICENSE NOTICE "${APPDIR}/usr/share/doc/${ID}/"
	sed -e "s/@VERSION@/${APP_VERSION}/" -e "s/@RELEASE_DATE@/${COMMIT_DATE}/" "${app}/res/${METAINFO}" > "${METAINFO_DIR}/${METAINFO}"
	cp "${METAINFO_DIR}/${METAINFO}" "${APPDIR}/usr/share/metainfo/"

	echo "${MYSELF}: creating ${OUTPUT}, version ${APP_VERSION}"
	# LINUXDEPLOY_OUTPUT_VERSION becomes X-AppImage-Version in the AppImage's desktop file
	LDAI_OUTPUT="${OUTPUT}" LINUXDEPLOY_OUTPUT_VERSION="${APP_VERSION}" "${LINUXDEPLOY}" --appdir "${APPDIR}" --output appimage
	echo "${MYSELF}: ready for distribution: ${OUTPUT}"
done

rm -rf "${APPDIR}"
