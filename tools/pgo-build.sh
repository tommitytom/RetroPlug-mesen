#!/usr/bin/env bash
# PGO for the Mesen core and the pack's wrapper (RETROPLUG_PGO, native/CMakeLists.txt; README, PGO): every phase in ONE
# build directory, so each object's .gcda lands beside it and the use build reads what the gen build's training wrote.
# The training is tools/pgo/train.ts, a session on the SDK's retroplug-cli with the built pack as its one pack.
#
#   tools/pgo-build.sh <sdk dir> <build dir> [--roms <dir>] [--toolchain <file>]
#
#   1. off  configure, build, train timed: the baseline (same directory and flags, no profile)
#   2. gen  configure, build, train: the profile (an instrumented build's timing means nothing)
#   3. use  configure, build, then prove the switch: no __gcov symbol left in the module, and a hot object whose
#           recompile (fixed -frandom-seed, so LTO's section names agree) differs with its profile beside it from
#           the same compile without, the two profile-less compiles first agreeing with each other
#   4. use  train timed again: tools/pgo/report.mjs's table, which fails when a scenario got slower or any scenario's
#           PCM moved
#
# --roms adds every .nes, .sms and .gg under <dir> to the training (local ROMs; this repo names none). The build dir is
# left configured for use, so tools/ci.sh run on it next tests and packs the profiled pack (ci.yml's linux-arm64
# release leg). RETROPLUG_MESEN_LTO=1 builds every phase with LTO, as tools/ci.sh does.
#
# --toolchain names a cross toolchain file (tools/cross-build.sh passes cmake/toolchains/aarch64-cortex-a53.cmake): the
# build dir must be new or already that cross build's, and the training runs the SDK's aarch64 retroplug-cli under
# qemu-aarch64-static, with QEMU_LD_PREFIX naming an arm64 root that holds the CLI's shared libraries (README, The local
# cross path). Emulated time is not device time, so a cross run skips phase 1 and the table, and holds the use build's
# PCM to the gen build's instead.
#
# Env: RP_PGO_MS (the measured window per pass), RP_PGO_ONLY (a scenario-name filter, for iterating).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
usage="usage: tools/pgo-build.sh <sdk dir> <build dir> [--roms <dir>] [--toolchain <file>]"
[ $# -ge 2 ] || { echo "$usage" >&2; exit 2; }
sdk="$(cd "$1" && pwd)"
mkdir -p "$2"
build="$(cd "$2" && pwd)"
shift 2
roms=""
toolchain=""
while [ $# -gt 0 ]; do
	case "$1" in
		--roms) roms="$(cd "${2:?$usage}" && pwd)"; shift 2 ;;
		--toolchain) toolchain="$(cd "$(dirname "${2:?$usage}")" && pwd)/$(basename "$2")"; shift 2 ;;
		*) echo "$usage" >&2; exit 2 ;;
	esac
done
# json <file> <member>: one member of a JSON file.
json() {
	node -e 'console.log(require(require("path").resolve(process.argv[1]))[process.argv[2]])' "$1" "$2"
}

[ -f "$sdk/retroplug-sdk.json" ] || { echo "pgo: $sdk is not a RetroPlug SDK (no retroplug-sdk.json)" >&2; exit 2; }
platform="$(json "$sdk/retroplug-sdk.json" platform)"
case "$platform" in
	linux-*) ;;
	*) echo "pgo: RETROPLUG_PGO is GCC's, and $sdk is a $platform SDK" >&2; exit 2 ;;
esac
version="$(json "$here/pack.json" version)"
pack="$build/packs/mesen/$version"
module="$pack/native/$platform/rp-mesen.so"
jobs="$(getconf _NPROCESSORS_ONLN)"

runner=()
if [ -n "$toolchain" ]; then
	command -v qemu-aarch64-static >/dev/null || {
		echo "pgo: qemu-aarch64-static not found (apt-get install qemu-user-static)" >&2
		exit 2
	}
	if [ -z "${QEMU_LD_PREFIX:-}" ] || [ ! -d "$QEMU_LD_PREFIX" ]; then
		echo "pgo: set QEMU_LD_PREFIX to an arm64 root holding retroplug-cli's shared libraries" \
			"(README, The local cross path)" >&2
		exit 2
	fi
	runner=(qemu-aarch64-static)
elif [ "$platform" = linux-arm64 ] && [ "$(uname -m)" != aarch64 ]; then
	echo "pgo: a linux-arm64 SDK on a $(uname -m) host is a cross build: use tools/cross-build.sh --pgo" >&2
	exit 2
fi

configure() { # configure <off|gen|use>
	local args=(-S "$here" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DRetroPlugSDK_DIR=$sdk/cmake"
		"-DRETROPLUG_PGO=$1" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)
	if [ -n "$toolchain" ]; then args+=("-DCMAKE_TOOLCHAIN_FILE=$toolchain"); fi
	if [ "${RETROPLUG_MESEN_LTO:-0}" = 1 ]; then args+=(-DRETROPLUG_MESEN_LTO=ON); fi
	cmake "${args[@]}"
}

build() {
	cmake --build "$build" --target retroplug-mesen-pack -j "$jobs"
}

# The profile counters in the module: more than 0 in gen, 0 in use. -Wno-missing-profile keeps a use build silent
# either way, so this is what says the phase really switched.
gcov_symbols() { nm "$module" 2>/dev/null | grep -c __gcov || true; }

# One training run from the repo's root (the ROM paths are relative to it), with the built version folder as the one
# pack and nothing of the user's, and the cores powered on in a fixed state so two builds' runs compare.
home="$build/pgo-home"
train() { # train <0|1: measure> <log>
	rm -rf "$home"
	mkdir -p "$home"
	(cd "$here" && env RETROPLUG_NO_BUNDLED_PACKS=1 RETROPLUG_PACKS_DIR="$home/packs" \
		RETROPLUG_PACKS_CACHE_DIR="$home/packs-cache" RETROPLUG_USER_CONFIG_DIR="$home/config" \
		RETROPLUG_DETERMINISTIC=1 RP_PGO_MEASURE="$1" RP_PGO_ROMS="$roms" \
		${runner[@]+"${runner[@]}"} "$sdk/bin/retroplug-cli" --pack "$pack" "$build/pgo/train.js") | tee "$2"
}

# Recompile one profiled object with its OWN recorded command, -o (and -MF) moved to a scratch path, and a fixed
# -frandom-seed (under LTO GCC names the .gnu.lto_* sections after a random seed, so two identical compiles would
# differ). GCC reads the profile from the .gcda named after the object it writes, so the caller decides whether one sits
# beside the scratch object: same compiler, flags and source, and the only difference is whether the profile reached it.
control_object() { # control_object <absolute object path> <scratch .o>
	node -e '
		const fs = require("fs"), path = require("path"), cp = require("child_process");
		const [db, obj, out] = process.argv.slice(1);
		const entry = JSON.parse(fs.readFileSync(db, "utf8")).find((c) => {
			const o = c.output || (/ -o ([^ ]+)/.exec(c.command) || [])[1];
			return o !== undefined && path.resolve(c.directory, o) === obj;
		});
		if (!entry) { console.error("no compile command for " + obj + " in " + db); process.exit(2); }
		const cmd = entry.command.replace(/ -o [^ ]+/, " -o " + out).replace(/-MF [^ ]+/, "-MF " + out + ".d") +
			" -frandom-seed=rp-pgo-control";
		const r = cp.spawnSync("bash", ["-c", cmd], { cwd: entry.directory, stdio: ["ignore", "ignore", "inherit"] });
		process.exit(r.status === null ? 1 : r.status);
	' "$build/compile_commands.json" "$1" "$2"
}

# At least one of the five most-counted objects (the largest .gcda files) compiles differently with its profile beside
# the scratch object than without it. Two compiles without it must agree first, or a difference proves nothing.
profile_read() {
	local obj ctl="$build/pgo-ctl"
	while read -r obj; do
		obj="${obj%.gcda}.o"
		rm -rf "$ctl"
		mkdir -p "$ctl"
		cp "${obj%.o}.gcda" "$ctl/with.gcda"
		mkdir -p "$ctl/a" "$ctl/b"
		control_object "$obj" "$ctl/with.o" && control_object "$obj" "$ctl/a/without.o" &&
			control_object "$obj" "$ctl/b/without.o" ||
			{ echo "pgo: the control compile of $obj failed" >&2; return 1; }
		if ! cmp -s "$ctl/a/without.o" "$ctl/b/without.o"; then
			echo "    ${obj#"$build"/}: two profile-less compiles differ, so it cannot tell (next object)"
			continue
		fi
		if ! cmp -s "$ctl/with.o" "$ctl/a/without.o"; then
			echo "    ${obj#"$build"/}: two profile-less compiles agree, and the compile with its profile differs"
			rm -rf "$ctl"
			return 0
		fi
		echo "    ${obj#"$build"/}: identical with and without its profile"
	done < <(find "$build" -name '*.gcda' -printf '%s\t%p\n' | sort -rn | head -5 | cut -f2)
	echo "pgo: no profiled object changed: the use build read no profile" >&2
	return 1
}

mkdir -p "$build/pgo"
node "$here/tools/pgo/bundle.mjs" "$sdk" "$here/tools/pgo/train.ts" "$build/pgo/train.js"

if [ -z "$toolchain" ]; then
	echo "==> 1/4 off: the baseline"
	configure off
	build
	train 1 "$build/pgo/off.log"
else
	echo "==> 1/4 off: skipped (a cross build is timed on the device)"
fi

echo "==> 2/4 gen: instrument and train"
# A profile left from an older tree would be a mismatch, not data: every gen starts from no counters.
find "$build" -name '*.gcda' -delete
configure gen
build
n="$(gcov_symbols)"
echo "    __gcov symbols in the module: $n"
[ "$n" -gt 0 ] || { echo "pgo: the gen module carries no profile counters" >&2; exit 1; }
train 0 "$build/pgo/gen.log"
n="$(find "$build" -name '*.gcda' | wc -l)"
echo "    $n .gcda files written"
[ "$n" -gt 0 ] || { echo "pgo: the training wrote no profile (did the CLI exit normally?)" >&2; exit 1; }

echo "==> 3/4 use: build with the profile"
configure use
build
n="$(gcov_symbols)"
echo "    __gcov symbols in the module: $n"
[ "$n" -eq 0 ] || { echo "pgo: the use module still carries profile counters" >&2; exit 1; }
profile_read

if [ -z "$toolchain" ]; then
	echo "==> 4/4 use: measure against off"
	train 1 "$build/pgo/use.log"
	node "$here/tools/pgo/report.mjs" "$build/pgo/off.log" "$build/pgo/use.log"
else
	echo "==> 4/4 use: the PCM against gen's (no timing under emulation)"
	train 0 "$build/pgo/use-hash.log"
	node "$here/tools/pgo/report.mjs" --hashes "$build/pgo/gen.log" "$build/pgo/use-hash.log"
fi
echo "pgo: built $pack"
