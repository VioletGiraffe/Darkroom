# AppRun hook, sourced by linuxdeploy's AppRun wrapper (bash, set -e) before the app starts; installed by create_appimage.sh.
# The bundled libva is used only when the system lacks one of its libraries: it looks for GPU drivers under the build distro's paths.

libva_fallback_dir="$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../libva-fallback"
# ldconfig is outside PATH for regular users on some distros
libva_system_libs="$( (ldconfig -p || /sbin/ldconfig -p) 2>/dev/null || true)"
for libva_lib in "${libva_fallback_dir}"/*; do
	if ! printf '%s\n' "${libva_system_libs}" | grep -qF "$(basename "${libva_lib}") ("; then
		export LD_LIBRARY_PATH="${libva_fallback_dir}${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
		break
	fi
done
