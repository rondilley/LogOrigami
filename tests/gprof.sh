#!/bin/sh
# Time and calls for each function. gprof takes 100 samples each second, so each file runs 8 times.
# zstd is not in the profile, only in the total. usage: gprof.sh FILE ...
cd "$(dirname "$0")/.." || exit 2
[ $# -gt 0 ] || { echo "usage: gprof.sh FILE ..." >&2; exit 2; }
P=$PWD/${B:-build/$(sh tests/system.sh)}/logami-prof
T=$(mktemp -d) || exit 2
trap 'rm -rf "$T"' EXIT
for m in compress decompress; do
    for f in "$@"; do
        in=$PWD/$f o=
        [ $m = decompress ] && { "$P" -T 1 -c "$in" > "$T/in"; in=$T/in; o=-d; }
        for i in 1 2 3 4 5 6 7 8; do (cd "$T" && GMON_OUT_PREFIX=$T/$m "$P" -T 1 $o -c "$in" > /dev/null) & done
        wait
    done
    echo "== $m"
    gprof -b -p "$P" "$T/$m".* | head -${LINES_MAX:-22}
done
