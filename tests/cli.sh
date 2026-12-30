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

# A size that can be calculated from the number before it uses no space. A size that does not agree stays.
awk 'BEGIN { for (i = 0; i < 4000; i++) { n = 1024 + i * 7919 % 9000000; k = n / 1024; u = "K"; if (k >= 1024) { k = int(k) / 1024; u = "M" }
    d = k < 10 ? 100 : k < 100 ? 10 : 1; t = int(k * d) / d; s = sprintf(d == 100 ? "%.2f" : d == 10 ? "%.1f" : "%d", t)
    printf "app: %d bytes (%s %sB) sent\n", n, s, u > "size"; printf "app: %d bytes sent\n", n > "nosize"
    printf "app: %d bytes (%d.%02d KB) sent\n", n, i % 7, i % 100 > "badsize" } }'
for f in size badsize; do "$L" --verify -c $f > z && "$L" -dc z | cmp -s - $f; ok $? "sizes: $f is lossless"; done
"$L" -c size > z; "$L" -c nosize > y; [ "$(wc -c < z)" -lt $(($(wc -c < y) + 100)) ]; ok $? "sizes: the text (1.39 KB) uses no space"

# The fractions of the times come from the line before, and two more time formats are known.
awk 'BEGIN { for (i = 0; i < 6000; i++) { m = i * 13 + i % 5; s = m / 1000; f = m % 1000; h = 3 + int(s / 3600); n = int(s / 60) % 60; s = int(s) % 60; w = i * 7 % 3 ? "open" : "close door"
    printf "2018-01-02 %02d:%02d:%02d.%03d %s\n", h, n, s, f, w > "msec"; printf "- 2018-01-02-%02d.%02d.%02d.%03d %s\n", h, n, s, f, w > "minus"
    printf "201812-%d:%d:%d:%d|%s\n", h, n, s, f, w > "short" } }'
for f in msec minus short; do "$L" --verify -c $f > z && "$L" -dc z | cmp -s - $f; ok $? "fractions: $f is lossless"
    [ "$(wc -c < z)" -lt 3000 ]; ok $? "fractions: $f is small"; done

# One sequence number for the lines of all templates.
awk 'BEGIN { n = 500000; for (i = 0; i < 9000; i++) { r = (r * 7919 + 12347) % 100003; n -= 1 + r % 3; w = r % 5
    printf "%d %s\n", n, (w == 0 ? "disk is full" : w == 1 ? "link up" : w == 2 ? "link down now" : w == 3 ? "fan 3 slow" : "user login failed") } }' > seq
"$L" --verify -c seq > z && "$L" -dc z | cmp -s - seq; ok $? "sequence numbers: lossless"
sed 's/^[0-9]* //' seq > noseq; "$L" -c noseq > y; [ $(($(wc -c < z) - $(wc -c < y))) -lt 3000 ]; ok $? "sequence numbers: less than 3 bits for each line"

# A UUID is one value of 16 bytes. Each one is in two lines.
awk 'function h(n,  s) { s = ""; while (n-- > 0) { r = (r * 7919 + 12347) % 1000003; s = s substr("0123456789abcdef", r % 16 + 1, 1) } return s }
    BEGIN { for (i = 0; i < 2000; i++) { u = h(8) "-" h(4) "-" h(4) "-" h(4) "-" h(12); printf "open req-%s ok\nclose %s\n", u, u } }' > uuid
"$L" --verify -c uuid > z && "$L" -dc z | cmp -s - uuid; ok $? "UUIDs: lossless"
[ "$(wc -c < z)" -lt 34000 ]; ok $? "UUIDs: 17 bytes or less for each different one"

# Quoted text is one string if this is smaller. Without this, each address and program name makes new templates.
awk 'function n(m) { r = (r * 7919 + 12347) % 1000003; return r % m }
    BEGIN { for (i = 0; i < 20000; i++) printf "10.0.0.%d \"GET /p%c/q%c%c HTTP/1.1\" %d \"Agent %c%c (%c; X) z\"\n", n(200), 97 + n(26), 97 + n(26), 97 + n(26), 200 + n(3), 97 + n(26), 97 + n(5), 97 + n(26) }' > web
"$L" --verify -c web > z && "$L" -dc z | cmp -s - web; ok $? "quoted text: lossless"
"$L" -T1 -c web | cmp -s - z; ok $? "quoted text: the same output with one thread"
[ "$("$L" -v -c web 2>&1 > /dev/null | sed -n 's/.*templates \([0-9]*\).*/\1/p')" -lt 100 ]; ok $? "quoted text: few templates"

# Lines at the limits of the lexer. Before 2026-12-26 they wrote after the end of a buffer.
awk 'BEGIN { for (i = 0; i < 200000; i++) printf "::1 "; print "" }' > ip6
dd if=/dev/zero of=zeros bs=1000000 count=12 2> err    # not "nul": this is a device on Windows
for f in ip6 zeros; do "$L" --verify -c $f > z && "$L" -dc z | cmp -s - $f; ok $? "limits: $f is lossless"; done

# The same large numbers in lines with different templates.
awk 'function x() { r = (r * 7919 + 12347) % 1000003; return 100000 + r % 900000 }
    BEGIN { for (i = 0; i < 2000; i++) b[i] = x() x() x(); for (k = 0; k < 4; k++) for (i = 0; i < 2000; i++)
    printf (k == 0 ? "receive blk_%s\n" : k == 1 ? "blk_%s is added to the map\n" : k == 2 ? "block blk_%s received\n" : "served blk_%s ok\n"), b[i] }' > far
"$L" --verify -c far > z && "$L" -dc z | cmp -s - far; ok $? "far links: lossless"
[ "$(wc -c < z)" -lt 20000 ]; ok $? "far links: each large number is stored one time"

# Many large numbers, each three times, in no sequence. The first ones look all different, but a value table is much smaller.
awk 'function x() { r = (r * 7919 + 12347) % 1000003; return 100000 + r % 900000 }
    BEGIN { for (i = 0; i < 16000; i++) b[i] = x() x() x(); for (i = 0; i < 48000; i++) printf "exception for blk_%s here\n", b[int(i * 7919 % 48000 / 3)] }' > table
"$L" --verify -c table > z && "$L" -dc z | cmp -s - table; ok $? "large value table: lossless"
[ "$(wc -c < z)" -lt 270000 ]; ok $? "large value table: each number is stored one time"

# Level 9 has larger blocks. The result does not change with the number of threads.
"$L" -9 -T1 -c web > z; cp z web.lgm9; "$L" -9 -T4 -c web | cmp -s - z && "$L" -dc z | cmp -s - web; ok $? "level 9: lossless, and the same output for each number of threads"

# The memory limit of the decoder. Each block of the first file needs approximately 110 MB, one after the other or not.
awk 'BEGIN { for (i = 0; i < 12000000; i++) print i % 7 }' > small; "$L" -c small > z
for t in 1 8; do
    is 1 "-M: a block above the limit, -T $t" "$L" -M 60 -T $t -t z
    grep -q 'too much memory' err; ok $? "-M: the message, -T $t"
    "$L" -M 400 -T $t -dc z | cmp -s - small; ok $? "-M: fewer threads, but the same text, -T $t"
done
"$L" -M 0 -dc z | cmp -s - small; ok $? "-M 0: no limit"
is 1 "--memory with --recover" "$L" --memory 60 --recover -c z
is 1 "-M: a dictionary above the limit" "$L" -M 1 -t web.lgm9
is 2 "-M with a bad number" "$L" -M x -t z

# Search. The addresses are in fields, in other text, and in a block without columns. tests/search has more tests.
awk 'BEGIN { for (i = 0; i < 40000; i++) { a = "10.1." i % 7 "." i % 251; b = sprintf("2001:db8::%x", i % 1000)
    printf "Dec 12 10:%02d:%02d h app[%d]: open %s port %d from %s\n", i / 60 % 60, i % 60, i % 99, a, i * 7919 % 60000, b
    if (i % 100 == 0) printf "\"GET http://%s/x\" ip%s %s.443 mac 00:1A:2b:3c:4d:%02x\n", a, a, a, i / 100 % 256 } }' > addr
"$L" -c addr > addr.lgm
is 0 "--search: an IPv4 address" "$L" --search 10.1.3.3 addr.lgm
grep -E '(^|[^0-9a-z.])10\.1\.3\.3([^0-9a-z]|$)' addr | cmp -s - out; ok $? "--search: the same lines as grep"
"$L" --search 010.001.003.003 < addr.lgm | cmp -s - out; ok $? "--search: a pipe, and zeros at the start"
is 0 "--search: an IPv6 address" "$L" --search 2001:0DB8:0::1f addr.lgm
grep 'from 2001:db8::1f$' addr | cmp -s - out; ok $? "--search: IPv6 by value"
is 0 "--search: a MAC address" "$L" --search 001a.2b3c.4d07 addr.lgm
grep '4d:07$' addr | cmp -s - out; ok $? "--search: MAC by value"
is 1 "--search: no result" "$L" --search 10.1.9.33 addr.lgm
[ ! -s out ] && [ ! -s err ]; ok $? "--search: no output without a result"
is 0 "--search: a word" "$L" --search from addr.lgm
grep -E '(^|[^0-9A-Za-z])from([^0-9A-Za-z]|$)' addr | cmp -s - out; ok $? "--search: the same lines as grep for a word"
is 1 "--search: a part of a word" "$L" --search fro addr.lgm
is 0 "--search: two terms" "$L" --search from --search 10.1.3.3 addr.lgm
grep from addr | grep -E '(^|[^0-9a-z.])10\.1\.3\.3([^0-9a-z]|$)' | cmp -s - out; ok $? "--search: only lines with the two terms"
is 0 "--count" "$L" --count --search 10.1.3.3 addr.lgm
"$L" --search 10.1.3.3 addr.lgm | wc -l | tr -d ' ' | cmp -s - out; ok $? "--count: the number of lines"
is 1 "--count: no result" "$L" --count --search nothing addr.lgm
[ "$(cat out)" = 0 ]; ok $? "--count: 0"
"$L" --count --search from addr.lgm addr.lgm > out; [ "$(grep -c '^addr.lgm:[0-9]' out)" = 2 ]; ok $? "--count: the names of two files"
is 0 "--summary" "$L" --summary --search from addr.lgm
[ "$(awk 'NR > 1 { n += $1 } END { print n }' out)" = "$("$L" --count --search from addr.lgm)" ]; ok $? "--summary: all lines"
grep -q '<IPV4>' out; ok $? "--summary: templates"
printf 'what? a*b\nother\n' | "$L" -c > star.lgm; [ "$("$L" --search 'a*b' star.lgm)" = 'what? a*b' ] && [ "$("$L" --search '?' star.lgm)" = 'what? a*b' ]; ok $? "--search: wildcards are usual characters"
"$L" --search 10.1.3.3 addr.lgm > one; is 0 "--index" "$L" --index addr.lgm
[ -s addr.lgm.lgi ]; ok $? "--index: makes FILE.lgm.lgi"
is 0 "--search with an index" "$L" -v --search 10.1.3.3 addr.lgm
cmp -s out one; ok $? "--search: the same output with an index"
grep -q 'index rejected' err; ok $? "--search -v: it used the index"
"$L" -v --no-index --search 10.1.3.3 addr.lgm 2>&1 > /dev/null | grep -q 'index'; [ $? = 1 ]; ok $? "--no-index"
is 0 "--index: writes over an old index" "$L" --index addr.lgm
cp addr.lgm copy.lgm; echo text > copy.lgm.lgi; is 1 "--index: does not write over a different file" "$L" --index copy.lgm
is 0 "--search: a file that is not an index" "$L" --search 10.1.3.3 copy.lgm
cmp -s out one && grep -q 'did not use it' err; ok $? "--search: it shows a message and finds the lines"
cp star.lgm copy2.lgm; cp addr.lgm.lgi copy2.lgm.lgi; "$L" --search other copy2.lgm > out 2> err; [ "$(cat out)" = other ] && grep -q 'not from this file' err; ok $? "--search: the index of a different file"
for i in 1 2; do awk -v v=$i 'BEGIN { for (i = 0; i < 200000; i++) printf "Dec 12 10:%02d:%02d gw app[%d]: open 10.9.%d.%d\n", i / 60 % 60, i % 60, i % 40, (i == 70000 ? 9 : i % 4), (i == 70000 ? v : 3 + i % 240) }' > same$i; "$L" same$i; done
"$L" --index same1.lgm; cp same1.lgm.lgi same2.lgm.lgi; "$L" --search 10.9.9.2 same2.lgm > out 2> err
[ "$(wc -c < same1.lgm)" = "$(wc -c < same2.lgm)" ] && [ "$(wc -l < out)" -eq 1 ] && grep -q 'not from this file' err; ok $? "--search: the index of a different file with the same size"
is 1 "--index: two files end to end" "$L" --index two; [ ! -e two.lgi ]; ok $? "--index: no incomplete index"
is 2 "--index with a pipe" "$L" --index < addr.lgm
is 2 "--index with --search" "$L" --index --search 1.1.1.1 addr.lgm
is 2 "--count without --search" "$L" --count addr.lgm
is 2 "--count and --summary" "$L" --count --summary --search from addr.lgm
is 2 "--search: no text" "$L" --search '' addr.lgm
is 2 "--search: a text that is too long" "$L" --search "$(printf '%0251d' 0)" addr.lgm
is 2 "--search with -d" "$L" -d --search 1.1.1.1 addr.lgm
is 2 "--search: a file that does not exist" "$L" --search 1.1.1.1 nothing
is 2 "--search: not a logami file" "$L" --search 1.1.1.1 addr
head -c 3000 addr.lgm > short; is 2 "--search: a file that is not complete" "$L" --search 10.1.3.33 short
cat addr.lgm addr.lgm > two; "$L" --search 10.1.3.3 two | wc -l > n2; "$L" --search 10.1.3.3 addr.lgm addr.lgm | wc -l | cmp -s - n2; ok $? "--search: two files, separate or end to end"
"$L" -T1 --search 10.1.3.3 addr.lgm > one; "$L" -T4 --search 10.1.3.3 addr.lgm | cmp -s - one; ok $? "--search: the same output with 1 and 4 threads"
"$L" -v --search 10.1.3.3 addr.lgm 2>&1 > /dev/null | grep -q 'lines agree'; ok $? "--search -v"

"$L" --progress -c keep 2> err > z && cmp -s z log.lgm; ok $? "--progress gives the same output"
[ "$(tail -n 1 err)" = "progress $(($(wc -c < keep))) $(($(wc -c < keep)))" ]; ok $? "--progress shows the end"
"$L" --progress -dc log.lgm 2> err | cmp -s - keep; ok $? "--progress gives the same output for -d"
awk '$1 != "progress" || $2 + 0 < last || $2 + 0 > $3 + 0 { bad = 1 } { last = $2 + 0 } END { exit bad || !NR }' err; ok $? "--progress does not go back"
is 2 "-T with a bad number" "$L" -T x log.lgm
"$L" --verify -c keep | cmp -s - log.lgm; ok $? "--verify gives the same output"
is 0 "--version" "$L" --version
grep -q '^logami [0-9]' out; ok $? "--version text"
is 0 "--help" "$L" --help
is 0 "-v" "$L" -v -c keep
grep -q 'times smaller' err && grep -q 'memory [0-9]' err; ok $? "-v shows the ratio and the memory"
echo "$((n - bad)) of $n command line tests are correct"
[ $bad = 0 ]
