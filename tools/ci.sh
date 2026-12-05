#!/usr/bin/env bash
# Builds and tests this pack on its own against a RetroPlug pack SDK (tools/fetch-sdk.sh): the pack and its .rppack,
# retroplug-mesen-test, and the CLI tests (test/cli) on the SDK's retroplug-cli with the built pack on its pack path.
# The repo's CI runs it on every pack platform against the SDK sdk.json pins, and RetroPlug's CI runs it against
# the SDK each of its own runs makes (its mesen-downstream job).
#
#   tools/ci.sh <sdk dir> <build dir>
#
# Needs CMake 3.27+, Ninja, a C++20 compiler (in the MSVC environment on Windows) and Node.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
sdk="$(cd "${1:?usage: tools/ci.sh <sdk dir> <build dir>}" && pwd)"
mkdir -p "${2:?usage: tools/ci.sh <sdk dir> <build dir>}"
build="$(cd "$2" && pwd)"
# json <file> <member>: one member of a JSON file.
json() {
	node -e 'console.log(require(require("path").resolve(process.argv[1]))[process.argv[2]])' "$1" "$2"
}

[ -f "$sdk/retroplug-sdk.json" ] || { echo "ci: $sdk is not a RetroPlug SDK (no retroplug-sdk.json)" >&2; exit 2; }
platform="$(json "$sdk/retroplug-sdk.json" platform)"
echo "ci: RetroPlug SDK $platform at $(json "$sdk/retroplug-sdk.json" commit)"

args=(-S "$here" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DRetroPlugSDK_DIR=$sdk/cmake")
if [ "$platform" = macos-universal ]; then args+=("-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"); fi
cmake "${args[@]}"
jobs="${NUMBER_OF_PROCESSORS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu)}"
cmake --build "$build" --target retroplug-mesen-pack-archive retroplug-mesen-test -j "$jobs"

exe=""
if [ "$platform" = windows-x64 ]; then exe=".exe"; fi
"$build/bin/retroplug-mesen-test$exe"

# The CLI tests run from the repo's root (their ROM paths are relative to it), with the built version folder as their
# one pack and nothing of the user's: no packs beside the CLI, an empty installed-packs root, no settings.
pack="$build/packs/mesen/$(json "$here/pack.json" version)"
home="$build/cli-home"
rm -rf "$home"
mkdir -p "$home"
cd "$here"
RETROPLUG_NO_BUNDLED_PACKS=1 RETROPLUG_PACKS_DIR="$home/packs" RETROPLUG_PACKS_CACHE_DIR="$home/packs-cache" \
	RETROPLUG_USER_CONFIG_DIR="$home/config" \
	"$sdk/bin/retroplug-cli$exe" --pack "$pack" test test/cli --out "$build/cli-test" --fail-on-skip \
	--allow-skip app-cores=1 --allow-skip mesen-state-ceiling=1 --allow-skip risa-m0-spike=1
echo "ci: passed ($platform)"
