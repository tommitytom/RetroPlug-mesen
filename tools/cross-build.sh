#!/usr/bin/env bash
# Builds the pack for the aarch64 handheld (Cortex-A53, muOS) on an x86_64 Linux host: against a linux-arm64 SDK
# (tools/fetch-sdk.sh <dir> linux-arm64, or RETROPLUG_SDK_ARCHIVE naming a RetroPlug cross build's archive), with
# cmake/toolchains/aarch64-cortex-a53.cmake and LTO on, and holds the module to muOS's glibc 2.38
# (tools/check-glibc-floor.sh). With --pgo it runs tools/pgo-build.sh's phases instead, training under
# qemu-aarch64-static (QEMU_LD_PREFIX; README, The local cross path). It builds the pack only: the tests run on a
# linux-arm64 machine (CI's leg) or the device.
#
#   tools/cross-build.sh <linux-arm64 sdk dir> <build dir> [--pgo [--roms <dir>]]
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
usage="usage: tools/cross-build.sh <linux-arm64 sdk dir> <build dir> [--pgo [--roms <dir>]]"
sdk="$(cd "${1:?$usage}" && pwd)"
mkdir -p "${2:?$usage}"
build="$(cd "$2" && pwd)"
shift 2
pgo=0
pgo_args=()
while [ $# -gt 0 ]; do
	case "$1" in
		--pgo) pgo=1; shift ;;
		--roms) pgo_args+=(--roms "${2:?$usage}"); shift 2 ;;
		*) echo "$usage" >&2; exit 2 ;;
	esac
done
[ "$pgo" = 1 ] || [ ${#pgo_args[@]} -eq 0 ] || { echo "cross-build: --roms goes with --pgo" >&2; exit 2; }
json() {
	node -e 'console.log(require(require("path").resolve(process.argv[1]))[process.argv[2]])' "$1" "$2"
}
[ -f "$sdk/retroplug-sdk.json" ] || { echo "cross-build: $sdk is not a RetroPlug SDK" >&2; exit 2; }
platform="$(json "$sdk/retroplug-sdk.json" platform)"
[ "$platform" = linux-arm64 ] || { echo "cross-build: $sdk is a $platform SDK, not linux-arm64" >&2; exit 2; }
command -v aarch64-linux-gnu-g++-13 >/dev/null || {
	echo "cross-build: aarch64-linux-gnu-g++-13 not found" \
		"(apt-get install g++-13-aarch64-linux-gnu libc6-dev-arm64-cross)" >&2
	exit 2
}
toolchain="$here/cmake/toolchains/aarch64-cortex-a53.cmake"
version="$(json "$here/pack.json" version)"

if [ "$pgo" = 1 ]; then
	RETROPLUG_MESEN_LTO=1 "$here/tools/pgo-build.sh" "$sdk" "$build" --toolchain "$toolchain" \
		${pgo_args[@]+"${pgo_args[@]}"}
else
	cmake -S "$here" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DRetroPlugSDK_DIR=$sdk/cmake" \
		"-DCMAKE_TOOLCHAIN_FILE=$toolchain" -DRETROPLUG_MESEN_LTO=ON
	cmake --build "$build" --target retroplug-mesen-pack -j "$(getconf _NPROCESSORS_ONLN)"
fi
"$here/tools/check-glibc-floor.sh" "$build/packs/mesen/$version"
echo "cross-build: $build/packs/mesen/$version (linux-arm64)"
