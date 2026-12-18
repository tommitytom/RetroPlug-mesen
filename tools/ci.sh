#!/usr/bin/env bash
# Builds and tests this pack on its own against a RetroPlug pack SDK (tools/fetch-sdk.sh): the TypeScript typecheck
# against the SDK's contract declarations, the pack, retroplug-mesen-test, and the CLI tests (test/cli) and the parity
# groups (test/parity) on the SDK's retroplug-cli with the built pack on its pack path, and last the .rppack. With
# MACOS_SIGN_IDENTITY set (the macOS CI leg, once the repository holds the signing secrets) the module is signed and
# notarized by tools/sign-pack.sh after the build and before the CLI tests, so the tested module is the signed one, and
# the archive carries it. The parity baselines hold exact audio bytes recorded on linux-x64-gnu13: with
# RP_PARITY_REQUIRE_TARGET=1 (or RP_PARITY_UPDATE=1, a re-record) this script first refuses a pack built by another
# compiler than the SDK's.
# The repo's CI runs it on every pack platform against the SDK sdk.json pins, and retroplug-packs' packs-ci runs it
# against the SDK of a chosen RetroPlug commit.
#
#   tools/ci.sh <sdk dir> <build dir>
#
# RETROPLUG_MESEN_LTO=1 in the environment builds the core with LTO (a release's build; default off).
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

# The typecheck: the SDK's tsconfig extended over this repo's TypeScript, written into the build folder (the SDK folder
# is this script's argument; the tracked tsconfig.json is the same config over .retroplug-sdk, for an editor and
# `npm run typecheck`) and run with the TypeScript the SDK installed.
# The tests (test/cli, test/parity) are not in it: they import the pack's own halves as pack:mesen/*, which the CLI
# resolves at run time and no declaration names, and they run on the SDK's CLI below.
if [ ! -f "$sdk/node_modules/typescript/bin/tsc" ]; then
	echo "ci: $sdk has no TypeScript (run tools/fetch-sdk.sh)" >&2
	exit 2
fi
# Written by node, which gets the paths in the platform's own form (Git bash's /d/a/... is not one on Windows) and
# escapes them for JSON.
node -e 'const [f, s, h] = process.argv.slice(1), p = require("path");
require("fs").writeFileSync(f, JSON.stringify({ extends: p.join(s, "types/tsconfig.json"),
  include: [p.join(h, "ts"), p.join(h, "examples"), p.join(h, "tools", "pgo")] }, null, 2));' \
	"$build/tsconfig.json" "$sdk" "$here"
node "$sdk/node_modules/typescript/bin/tsc" -p "$build/tsconfig.json"
echo "ci: typecheck passed"

args=(-S "$here" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DRetroPlugSDK_DIR=$sdk/cmake")
if [ "$platform" = macos-universal ]; then args+=("-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"); fi
# A release's pack build (a tag, or the workflow's dry run) sets RETROPLUG_MESEN_LTO=1: the core is LTO'd (about 10%
# faster on the handhelds, much slower links), which the dev loop and ordinary CI leave off.
if [ "${RETROPLUG_MESEN_LTO:-0}" = 1 ]; then args+=("-DRETROPLUG_MESEN_LTO=ON"); fi
cmake "${args[@]}"
jobs="${NUMBER_OF_PROCESSORS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu)}"
cmake --build "$build" --target retroplug-mesen-pack retroplug-mesen-test -j "$jobs"

exe=""
if [ "$platform" = windows-x64 ]; then exe=".exe"; fi

# The exact-audio parity baselines are only comparable between builds of one compiler family and major version: the
# SDK's retroplug-sdk.json names the compiler RetroPlug's build used ("GNU 13.3.0"), CMakeLists.txt writes this build's
# (compiler.txt, "GNU 13.3.0" too), and the IDs and majors must agree.
if [ "${RP_PARITY_REQUIRE_TARGET:-}" = 1 ] || [ "${RP_PARITY_UPDATE:-}" = 1 ]; then
	sdk_compiler="$(json "$sdk/retroplug-sdk.json" compiler)"
	pack_compiler="$(cat "$build/compiler.txt")"
	if [ "${sdk_compiler%% *}" != "${pack_compiler%% *}" ] || \
		[ "$(echo "${sdk_compiler#* }" | cut -d. -f1)" != "$(echo "${pack_compiler#* }" | cut -d. -f1)" ]; then
		echo "ci: the pack was built with '$pack_compiler' but the SDK (and the parity baselines) with '$sdk_compiler':" \
			"build with the same compiler ID and major version (CC=gcc-13 CXX=g++-13 for GNU 13)" >&2
		exit 2
	fi
	echo "ci: compiler $pack_compiler matches the SDK's $sdk_compiler"
fi

"$build/bin/retroplug-mesen-test$exe"

version="$(json "$here/pack.json" version)"
pack="$build/packs/mesen/$version"
if [ "$platform" = macos-universal ] && [ -n "${MACOS_SIGN_IDENTITY:-}" ]; then
	"$here/tools/sign-pack.sh" "$pack"
	# The notary credentials are for the signing alone: the CLI tests and the parity run must not inherit them.
	unset MACOS_NOTARY_APPLE_ID MACOS_NOTARY_PASSWORD MACOS_NOTARY_TEAM_ID
fi

# The CLI tests run from the repo's root (their ROM paths are relative to it), with the built version folder as their
# one pack and nothing of the user's: no packs beside the CLI, an empty installed-packs root, no settings.
home="$build/cli-home"
rm -rf "$home"
mkdir -p "$home"
cd "$here"
# cli_test <folder> <out dir> <retroplug-cli test arguments...>: one folder of tests, as above.
cli_test() {
	local dir="$1" out="$2"
	shift 2
	RETROPLUG_NO_BUNDLED_PACKS=1 RETROPLUG_PACKS_DIR="$home/packs" RETROPLUG_PACKS_CACHE_DIR="$home/packs-cache" \
		RETROPLUG_USER_CONFIG_DIR="$home/config" \
		"$sdk/bin/retroplug-cli$exe" --pack "$pack" test "$dir" --out "$out" --fail-on-skip "$@"
}
cli_test test/cli "$build/cli-test" \
	--allow-skip app-cores=1 --allow-skip mesen-state-ceiling=1 --allow-skip risa-m0-spike=1
# The parity groups hash exact output, so their cores power on in a fixed state: the CLI hands every file its parent's
# environment, so the variable is set for this whole invocation rather than per file. gba needs nanoloop, which no
# public repo carries, and skips both its cases.
RETROPLUG_DETERMINISTIC=1 cli_test test/parity "$build/parity-test" --allow-skip gba=2

# Last, so the archive holds what was tested (and signed).
cmake "-DDIR=$pack" "-DOUT=$build/packs/mesen-$version.rppack" -P "$sdk/cmake/pack-archive.cmake"
echo "ci: passed ($platform)"
