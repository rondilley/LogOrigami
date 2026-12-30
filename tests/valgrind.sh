#!/bin/sh
# Memcheck: bad reads and writes, undefined values, leaks. Compress, decompress, and damaged input.
# Edge cases below 1 MB, and the first 300 KB of each other log. usage: valgrind.sh [FILE ...]
cd "$(dirname "$0")/.." || exit 2
export B="${B:-build/$(sh tests/system.sh)}"
V=${VALGRIND:-valgrind}
command -v ${V%% *} > /dev/null || { echo "valgrind is not installed" >&2; exit 2; }
T=$(mktemp -d) && export T V || exit 2
trap 'rm -rf "$T"' EXIT
if [ "$(uname -s)" = FreeBSD ]; then                       # its libc keeps the buffer of stdout until exit: not a leak
    printf '{\n stdout buffer\n Memcheck:Leak\n match-leak-kinds: reachable\n fun:malloc\n fun:setvbuf\n fun:one\n}\n' > "$T/libc.supp"
    V="$V --suppressions=$T/libc.supp"
fi
[ $# -gt 0 ] || set -- $(find samples -name '*.log')
one='
n=$(echo "$1" | tr / _); s=$T/$n; r=0
if [ $(wc -c < "$1") -lt 1000000 ]; then cp "$1" "$s"; else head -c 300000 "$1" > "$s"; fi
v="$V -q --error-exitcode=99 --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all"
$v $B/logami -9 -c "$s" > "$s.z" 2> "$s.e1" || { r=1; cat "$s.e1"; }
$v $B/logami -dc "$s.z" 2> "$s.e2" | cmp -s - "$s" || r=1
[ -s "$s.e2" ] && { r=1; cat "$s.e2"; }
# The index, and a search with it. Exit 1 is correct: no line agrees.
$v $B/logami --index "$s.z" 2> "$s.e2" || { r=1; cat "$s.e2"; }
for w in 10 10.0.0.1; do $v $B/logami -T 2 --search $w "$s.z" > /dev/null 2> "$s.e2"; [ $? -gt 1 ] && { r=1; cat "$s.e2"; }; done
# Damage: one changed byte, and a file that stops early. An error message is correct, exit 99 is not.
z=$(wc -c < "$s.z")
head -c $((z * 2 / 3)) "$s.z" > "$s.d1"
{ head -c $((z / 2)) "$s.z"; printf "\377"; tail -c +$((z / 2 + 2)) "$s.z"; } > "$s.d2"
for d in "$s.d1" "$s.d2"; do $v $B/logami -t "$d" 2> "$s.e3"; [ $? = 99 ] && { r=1; cat "$s.e3"; }
    $v $B/logami --recover -t "$d" 2> "$s.e4"; [ $? = 99 ] && { r=1; cat "$s.e4"; }; done
[ $r = 0 ] && echo ok >> "$T/count" || echo "ERROR: $1"
rm -f "$s"*'
printf '%s\0' "$@" | xargs -0 -n 1 -P 8 sh -c "$one" sh
n=$(grep -c ok "$T/count")
echo "valgrind: $n of $# files have no errors and no leaks"
[ "$n" = $# ]
