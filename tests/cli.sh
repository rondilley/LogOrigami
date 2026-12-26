#!/bin/sh
# Tests of the installed behavior. They need only a POSIX shell and awk, and make their own data.
# usage: LOGAMI=/path/to/logami tests/cli.sh
L=${LOGAMI:-}
if [ -z "$L" ]; then L=$(dirname "$0")/../logami; "$L.exe" -V > /dev/null 2>&1 && L=$L.exe; fi    # Windows
F=$(cd "$(dirname "$0")/format1" && pwd) || exit 2
case $L in /*) ;; *) L=$PWD/$L ;; esac
"$L" -V > /dev/null 2>&1 || { echo "cli.sh: $L does not operate on this system. Build it here first" >&2; exit 2; }
T=$(mktemp -d) || exit 2
trap 'rm -rf "$T"' EXIT
cd "$T" || exit 2
n=0 bad=0
ok() { n=$((n + 1)); if [ "$1" = 0 ]; then :; else bad=$((bad + 1)); echo "FAILED: $2"; fi; }
is() { want=$1 name=$2; shift 2; "$@" > out 2> err; ok "$([ $? = "$want" ]; echo $?)" "$name (exit status)"; }

awk 'BEGIN { for (i = 0; i < 60000; i++) {
    printf "Dec %2d %02d:%02d:%02d host%d sshd[%d]: Failed password for user%d from 10.%d.%d.%d port %d ssh2\n", 1 + i / 9000, i / 3600 % 24, i / 60 % 60, i % 60, i % 3, 1000 + i % 77, i * 7 % 31, i % 4, i * 13 % 251, i * 31 % 253, 1024 + i * 7919 % 60000
    if (i % 5 == 0) printf "2026-12-%02dT%02d:%02d:%02d.%06d+00:00 fw id=%08x len=%d 2001:db8::%x\n", 1 + i / 9000, i / 3600 % 24, i / 60 % 60, i % 60, i, i * 40503 % 2147483647, i % 1500, 1 + i % 9999
} }' > log
: > empty
printf '\n' > newline
printf 'no newline at the end 12' > nonl
printf 'a\0b\r\n\0\0\377\376 007 0x1F 1.2.3.4\n\n' > binary
awk 'BEGIN { for (i = 0; i < 300000; i++) printf "x%dy", i }' > longline
for f in log empty newline nonl binary longline; do
    for l in 1 3 9; do
        "$L" -$l -c $f > z && "$L" -dc z | cmp -s - $f; ok $? "$f: level $l is lossless"
    done
    "$L" < $f > z2 && "$L" -3 -c $f | cmp -s - z2; ok $? "$f: stdin and a file give the same output"
done
"$L" -c log > z; [ $(($(wc -c < z) * 8)) -lt "$(wc -c < log)" ]; ok $? "log: 8 times smaller"

is 0 "compress to log.lgm" "$L" log
[ -f log ] && [ -f log.lgm ]; ok $? "the source file stays"
is 1 "does not write over a file" "$L" log
is 0 "-f writes over a file" "$L" -f log
cp log keep; rm log
is 0 "decompress log.lgm" "$L" --decompress log.lgm
cmp -s log keep; ok $? "log.lgm gives the source"
is 0 "-t" "$L" --test log.lgm
is 2 "-t with -o" "$L" -t -o x log.lgm
[ ! -e x ]; ok $? "-t writes no file"
is 0 "--output" "$L" -d --output o1 log.lgm
cmp -s o1 keep; ok $? "--output gives the source"
is 1 "-d with a different file name" "$L" -d keep
is 1 "a file that does not exist" "$L" nothing
is 1 "a directory" "$L" .
is 2 "an unknown option" "$L" --nothing
is 1 "text is not a logami file" "$L" -t keep
cat log.lgm log.lgm > two; "$L" -dc two > o2; cat keep keep | cmp -s - o2; ok $? "two files end to end"

# On Windows, sh makes a copy and not a link without this variable. A link needs the developer mode or an administrator.
if MSYS=winsymlinks:nativestrict ln -s keep s.lgm 2> /dev/null && [ -L s.lgm ]; then
    cp keep s; cp keep keep2
    is 1 "-f does not write through a symbolic link" "$L" -f s
    cmp -s keep keep2; ok $? "the target of the link did not change"
else echo "SKIPPED: this system cannot make a symbolic link"; fi

# head of macOS refuses the count 0
first() { [ "$1" = 0 ] || head -c "$1" log.lgm; }
s=$(wc -c < log.lgm)
for at in 0 9 20 50 100 $((s / 2)) $((s - 10)); do
    { first "$at"; printf '\245\132'; tail -c +$((at + 3)) log.lgm; } > dmg
    is 1 "damage at byte $at" "$L" -t dmg
    first "$at" > short
    is 1 "a file of $at bytes" "$L" -t short
done

cat keep keep keep keep keep keep keep keep > big
"$L" -T 1 -c big > t1
for t in 2 5 0; do "$L" -T $t -c big | cmp -s - t1; ok $? "-T $t gives the same output"; "$L" -T $t -dc t1 | cmp -s - big; ok $? "-T $t decompresses"; done
s1=$(wc -c < t1)
{ head -c $((s1 * 2 / 3)) t1; printf '\245\132'; tail -c +$((s1 * 2 / 3 + 3)) t1; } > dmg
"$L" -T 4 -dc dmg > part 2> err; ok "$([ $? = 1 ]; echo $?)" "threads: damage gives an error"
[ -s part ] && head -c "$(wc -c < part)" big | cmp -s - part; ok $? "threads: the good blocks before the damage"

# Damage recovery. Each part has its own templates and strings, so the later blocks need the dictionary copy.
for k in a b c; do sed "s/Failed password for user/$k failed for $k/; s/ ssh2/ $k/" keep; done > parts
cat parts parts parts > three; "$L" -c three > t3
u32() { od -An -tu1 -j "$1" -N 4 t3 | awk 'NF { print $1 + 256 * ($2 + 256 * ($3 + 256 * $4)) }'; }
b1=$((48 + 64 + $(u32 64))); n0=$(u32 60); n1=$(u32 $((b1 + 12)))      # block 1: its place. Source bytes of blocks 0 and 1
flip() { { head -c "$1" t3; printf '\245\132'; tail -c +$(($1 + 3)) t3; } > dmg; }
{ head -c "$n0" three; tail -c +$((n0 + n1 + 1)) three; } > want
flip $((b1 + 100)); is 1 "--recover: damage in a block" "$L" --recover dmg -o rec
cmp -s rec want; ok $? "--recover: all text but that of the damaged block"
grep -q "block 1 is lost: $n1 bytes" err; ok $? "--recover: names the lost block"
flip $((b1 + 20)); "$L" --recover -c dmg 2> /dev/null | cmp -s - want; ok $? "--recover: damage in a block header"
{ head -c $((b1 + 70)) t3; tail -c +$((b1 + 90)) t3; } > dmg; "$L" --recover -c dmg 2> /dev/null | cmp -s - want; ok $? "--recover: missing bytes"
flip 20; is 0 "--recover: damage in the file header" "$L" --recover -f dmg -o rec
cmp -s rec three; ok $? "--recover: the file header is not necessary"
is 0 "--recover: a good file" "$L" --recover -t t3
cat t3 | "$L" --recover -c > out 2> err; ok "$([ $? = 1 ]; echo $?)" "--recover: refuses a pipe"
is 1 "--recover: a file without good blocks" "$L" --recover -t keep

# Files of format version 1. Each later version must read them.
while read -r sum size name; do
    "$L" -dc "$F/$name.lgm" | cksum | { read -r a b; [ "$a $b" = "$sum $size" ]; }; ok $? "format 1: $name"
done < "$F/cksum"

# Times without a year, and times as seconds since 1970. A number of 10 digits that is not a time stays a number.
awk 'BEGIN { for (i = 0; i < 4000; i++) printf "[04.%02d %02d:%02d:%02d] app: open %d\n", 1 + i / 200, i / 9 % 24, i / 7 % 60, i % 60, i % 5 }' > dot
awk 'BEGIN { for (i = 0; i < 4000; i++) printf "node-%d status %d up\n", i % 9, 1145552216 + i * 7 }' > sec
awk 'BEGIN { for (i = 0; i < 4000; i++) printf "id %d%05d n %d\n", 10000 + i * 7919 % 90000, i * 104729 % 100000, i }' > ids
for f in dot sec ids; do "$L" --verify -c $f > z && "$L" -dc z | cmp -s - $f; ok $? "times: $f is lossless"; done
"$L" -c sec > z; [ "$(wc -c < z)" -lt 700 ]; ok $? "times: seconds since 1970 are line times"

is 2 "-T with a bad number" "$L" -T x log.lgm
"$L" --verify -c keep | cmp -s - log.lgm; ok $? "--verify gives the same output"
is 0 "--version" "$L" --version
grep -q '^logami [0-9]' out; ok $? "--version text"
is 0 "--help" "$L" --help
is 0 "-v" "$L" -v -c keep
grep -q 'times smaller' err && grep -q 'memory [0-9]' err; ok $? "-v shows the ratio and the memory"
echo "$((n - bad)) of $n command line tests are correct"
[ $bad = 0 ]
