#!/usr/bin/env bash
# Holds a built Linux pack's native module to a glibc floor: `readelf -V` on it must name no GLIBC_ version above <max>,
# 2.38 by default (muOS's glibc on the Anbernic handheld), or the module would not load there. ci.yml's linux-arm64 leg
# and tools/cross-build.sh run it.
#
#   tools/check-glibc-floor.sh <pack version folder> [<max glibc>]     e.g. build-ci/packs/mesen/0.4.0
set -euo pipefail

dir="${1:?usage: tools/check-glibc-floor.sh <pack version folder> [<max glibc>]}"
max="${2:-2.38}"
shopt -s nullglob
modules=("$dir"/native/linux-*/*.so)
[ ${#modules[@]} -gt 0 ] || { echo "glibc-floor: no Linux module under $dir/native" >&2; exit 2; }
status=0
for m in "${modules[@]}"; do
	top="$(readelf -V "$m" | grep -oE 'GLIBC_[0-9]+(\.[0-9]+)+' | cut -d_ -f2 | sort -uV | tail -1 || true)"
	if [ -z "$top" ]; then
		echo "glibc-floor: $m needs no GLIBC_ version at all (floor $max)"
	elif [ "$(printf '%s\n%s\n' "$top" "$max" | sort -V | tail -1)" != "$max" ]; then
		echo "glibc-floor: $m needs GLIBC_$top, above $max" >&2
		status=1
	else
		echo "glibc-floor: $m needs at most GLIBC_$top (floor $max)"
	fi
done
exit $status
