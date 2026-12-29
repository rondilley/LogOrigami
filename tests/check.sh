#!/bin/sh
# Lossless test. For each file: compress, decompress, compare. Also: the output must be the same
# with each fast path on and off (-x), and the sanitizer build must give the same output. That build
# also uses --verify. The number of threads must not change the output, and must not cause data races.
# usage: check.sh [FILE ...]   (default: the full corpus)
cd "$(dirname "$0")/.." || exit 2
B=${B:-build/$(sh tests/system.sh)}
export L=$B/logami S=$B/logami-san R=$B/logami-tsan
A=$(command -v setarch) && A="$A -R"; export A             # Linux: the thread sanitizer needs fixed addresses
[ $# -gt 0 ] || set -- $(find samples -name '*.log')
T=$(mktemp -d) && export T || exit 2
trap 'rm -rf "$T"' EXIT
one='
f=$1; t=$T/$(echo "$f" | tr / _); r=0
$L -c "$f" > "$t.z" && $L -dc "$t.z" | cmp -s - "$f" || { echo "ERROR: $f: not lossless"; r=1; }
$L -c < "$f" | cmp -s - "$t.z" || { echo "ERROR: $f: stdin gives a different output"; r=1; }
for x in 0 1 2 4 6; do $L -x $x -c "$f" | cmp -s - "$t.z" || { echo "ERROR: $f: -x $x changes the output"; r=1; }; done
$S --verify -c "$f" > "$t.s" && cmp -s "$t.s" "$t.z" || { echo "ERROR: $f: sanitizer build, compress"; r=1; }
$S -dc "$t.z" | cmp -s - "$f" || { echo "ERROR: $f: sanitizer build, decompress"; r=1; }
# The search with and without an index: the same lines with the sanitizer build and each number of threads.
w=$(head -c 2000 "$f" | tr -cs "0-9A-Za-z" "\n" | grep . | sed -n 7p); [ -n "$w" ] || w=10
$L --no-index --search "$w" "$t.z" > "$t.l" 2> /dev/null; $S --index "$t.z" || { echo "ERROR: $f: --index"; r=1; }
for n in 1 4; do $S -T $n --search "$w" "$t.z" 2>&1 | cmp -s - "$t.l" || { echo "ERROR: $f: --search $w with -T $n"; r=1; }; done
for n in 1 3; do $L -T $n -c "$f" | cmp -s - "$t.z" || { echo "ERROR: $f: -T $n changes the output"; r=1; }; done
if [ $(wc -c < "$f") -gt 16777216 ]; then           # more than one block: look for data races
    $A $R -T 4 --search "$w" "$t.z" 2>&1 | cmp -s - "$t.l" || { echo "ERROR: $f: thread sanitizer, --search"; r=1; }
    $A $R -T 4 -c "$f" 2> "$t.e" | cmp -s - "$t.z" && $A $R -T 4 -dc "$t.z" 2>> "$t.e" | cmp -s - "$f" && [ ! -s "$t.e" ] || { echo "ERROR: $f: thread sanitizer"; head -20 "$t.e"; r=1; }
fi
rm -f "$t".*; [ $r = 0 ] && echo ok >> "$T/count"; exit $r'
printf '%s\0' "$@" | xargs -0 -n 1 -P 8 sh -c "$one" sh
n=$(grep -c ok "$T/count")
echo "$n of $# files are correct"
[ "$n" = $# ]
