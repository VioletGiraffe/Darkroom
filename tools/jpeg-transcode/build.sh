#!/bin/sh

# Builds jpeg_transcode into bin/<configuration>. Exit codes as scripts/build.sh's.
# Argument, optional:
#   debug  build the debug configuration

set -u

CONFIG=release
if [ "${1:-}" = debug ]; then
	CONFIG=debug
	shift
fi

if [ $# -gt 0 ]; then
	echo "Unknown argument: $1" >&2
	exit 2
fi

TOOL_DIR="$(cd "$(dirname "$0")" && pwd)"
. "${TOOL_DIR}/../../scripts/environment.sh"

install_vcpkg_dependencies
run_qmake jpeg-transcode.pro "${CONFIG}" "${TOOL_DIR}"
make -j"${JOBS}" || exit 1
