#!/bin/sh
# Measures logami on this computer and writes a report, to compare different systems.
#
# usage: system_bench.sh [-l LOGAMI] [-o DIR] [-n RUNS] [-s MB] [-t MB] [-a] [-m TEXT] [LOG ...]
#        system_bench.sh -c [FILE.csv ...]     one table with the results of all systems, on stdout
#   -l LOGAMI  the program (default: ./logami or build/SYSTEM/logami of this source tree)
#   -o DIR     directory for the results (default: docs/benchmarks)
#   -n RUNS    smallest number of measured runs; the result is the median (default 5)
#   -s MB      size of the synthetic log for one thread (default 128)
#   -t MB      size of the synthetic log for more threads (default 512)
#   -a         all tools: also gzip -6, xz -6 and zstd -19 (slow)
#   -m TEXT    a remark for the report, for example "laptop on battery"
#   LOG        more logs to measure. The report contains their file names, but not their text.
#
# Results: NAME.md (report) and NAME.csv (all values). NAME has the system, the CPU, and the time.
# The report has no host name, user name, address, or serial number.
# It needs a POSIX shell, awk, and a C compiler. zstd, xz, and gzip are optional.
# On Windows, use the MSYS2 UCRT64 shell.
# Exit code: 0 = correct, 1 = a test failed (the report shows which one), 2 = cannot start.
set -u
export LC_ALL=C

HERE=$(cd "$(dirname "$0")" && pwd) || exit 2
ROOT=$(cd "$HERE/../.." && pwd) || exit 2
LOGAMI='' OUT=$ROOT/docs/benchmarks RUNS=5 ONE=128 MANY=512 ALL=0 NOTE='' COMPARE=0
die() { echo "system_bench.sh: $*" >&2; exit 2; }
number() { case $1 in ''|0*|*[!0-9]*|??????*) die "$2 must be a number from 1 to $3" ;; esac; [ "$1" -le "$3" ] || die "$2 must be a number from 1 to $3"; }
while getopts l:o:n:s:t:m:ach f; do case $f in
    l) LOGAMI=$OPTARG ;; o) OUT=$OPTARG ;; n) RUNS=$OPTARG ;; s) ONE=$OPTARG ;; t) MANY=$OPTARG ;;
    m) NOTE=$OPTARG ;; a) ALL=1 ;; c) COMPARE=1 ;;
    h) sed -n '2,/^set /s/^# \{0,1\}//p' "$0"; exit 0 ;;
    *) die "unknown option. Use -h for help" ;;
esac; done
shift $((OPTIND - 1))

# ---- the table of all systems ----
if [ $COMPARE = 1 ]; then
    if [ $# = 0 ]; then set -- "$OUT"/*.csv; fi
    [ -r "$1" ] || die "no results in $OUT"
    exec awk -F, '
        FNR == 1 { next }
        $5 == "synthetic" { k = FILENAME; if (!(k in os)) { os[k] = $2; cpu[k] = $3; cores[k] = $4; order[++n] = k; mb[k] = $8 / 1e6 }
            c[k, $6] = $8 / 1e6 / $10; d[k, $6] = $17 ? $8 / 1e6 / $17 : 0; 
            if ($6 ~ /^logami/) { x = $6 "," $8; if (!(x in ck)) ck[x] = $24; else if (ck[x] != $24) differ[$6] = 1 } }
        $5 == "threads" { v = $8 / 1e6 / $13; if (v > best[k = FILENAME]) { best[k] = v; bt[k] = $7 } }
        END {
            print "| System | CPU | Cores / threads | Log MB | logami -1 | logami -3 | logami -9 | zstd -3 | Best with threads |"
            print "|---|---|---|---|---|---|---|---|---|"
            split("logami -1,logami -3,logami -9,zstd -3", t, ",")
            for (i = 1; i <= n; i++) { k = order[i]
                printf "| %s | %s | %s | %d ", os[k], cpu[k], cores[k], mb[k]
                for (j = 1; j <= 4; j++) if ((k, t[j]) in c) printf "| %.0f / %.0f ", c[k, t[j]], d[k, t[j]]; else printf "| - "
                if (k in best) printf "| %.0f (%d threads) |\n", best[k], bt[k]; else print "| - |" }
            print "\nAll speeds are MB/s: compress / decompress. The last column is compression with level 3."
            for (x in differ) print "\nCaution: the compressed bytes of " x " are not the same on all systems. Compare the logami versions."
        }' "$@"
fi

# The programs that end with .exe are native Windows programs. "tool" measures them with Windows functions.
EXE=''
case $(uname -s) in MINGW*|MSYS*) EXE=.exe ;; esac
number "$RUNS" -n 99; number "$ONE" -s 99999; number "$MANY" -t 99999
if [ -z "$LOGAMI" ]; then
    for f in "$ROOT/logami$EXE" "$ROOT/build/$(sh "$ROOT/tests/system.sh")/logami$EXE"; do "$f" -V > /dev/null 2>&1 && { LOGAMI=$f; break; }; done
fi
case $LOGAMI in '') die "no logami program: build it first, or use -l" ;; /*) ;; *) LOGAMI=$PWD/$LOGAMI ;; esac
for f in "$@"; do [ -r "$f" ] && [ -s "$f" ] || die "cannot read $f, or it is empty"; done
[ -z "$EXE" ] || LOGAMI=${LOGAMI%.exe}.exe
"$LOGAMI" -V > /dev/null 2>&1 || die "$LOGAMI does not operate on this system ($(uname -s) $(uname -m)). Build it here first"
mkdir -p "$OUT" || exit 2
OUT=$(cd "$OUT" && pwd) || exit 2
T=$(mktemp -d "${TMPDIR:-/tmp}/logami-bench.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
trap 'exit 2' HUP INT TERM
CC=${CC:-cc}
# shellcheck disable=SC2086
$CC -std=gnu99 -O2 -o "$T/tool" "$HERE/bench_tool.c" || die "cannot compile bench_tool.c with $CC"
# macOS: no sleep before the end of this script
if command -v caffeinate > /dev/null; then caffeinate -i -w $$ & fi
need=$(((ONE + MANY + MANY / 2) * 1000)) free=$(df -Pk "$T" | awk 'NR == 2 { print $4 }')
[ "${free:-$need}" -ge "$need" ] || die "$T needs $((need / 1000)) MB of free space. Set TMPDIR, or use -s and -t"

# ---- the system ----
sc() { sysctl -n "$1" 2>/dev/null; }                       # BSD and macOS
rd() { [ -r "$1" ] && cat "$1" 2>/dev/null; }
mib() { awk -v b="${1:-0}" 'BEGIN { if (b > 0) printf "%.0f MiB", b / 1048576 }'; }
kib() { awk -v b="${1:-0}" 'BEGIN { if (b > 0) printf "%.0f KiB", b / 1024 }'; }
SYS=$(uname -s) ARCH=$(uname -m) KERNEL=$(uname -r)
os='' cpu='' phys='' logical='' page='' freq='' ram='' l1='' l2='' l3='' feat='' virt='' power='' gov='' huge=''
logical=$(getconf _NPROCESSORS_ONLN 2>/dev/null || getconf NPROCESSORS_ONLN 2>/dev/null)
case $SYS in
Linux)
    os=$(. /etc/os-release 2>/dev/null && echo "${PRETTY_NAME:-}")
    cpu=$(awk -F': *' '/^(model name|Model|cpu model|cpu)[ \t]*:/ { print $2; exit }' /proc/cpuinfo)
    if command -v lscpu > /dev/null; then
        [ -n "$cpu" ] || cpu=$(lscpu | awk -F': *' '/^Model name/ { print $2; exit }')
        phys=$(lscpu -p=CORE,SOCKET 2>/dev/null | grep -v '^#' | sort -u | wc -l | tr -d ' ')
        virt=$(lscpu | awk -F': *' '/^Hypervisor vendor/ { print $2 }')
    fi
    freq=$(rd /sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq | awk '{ printf "%.0f MHz", $1 / 1000 }')
    gov=$(rd /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor)
    ram=$(awk '/^MemTotal/ { printf "%.0f MiB", $2 / 1024 }' /proc/meminfo)
    for d in /sys/devices/system/cpu/cpu0/cache/index*; do
        case "$(rd "$d/level") $(rd "$d/type")" in
        '1 Data') l1=$(rd "$d/size") ;; '2 '*) l2=$(rd "$d/size") ;; '3 '*) l3=$(rd "$d/size") ;; esac
    done
    feat=$(awk '/^(flags|Features)/ { for (i = 1; i <= NF; i++) if ($i ~ /^(sse4_2|avx2|bmi2|avx512f|avx512bw|asimd|sve|sve2|crc32)$/) printf "%s ", $i; exit }' /proc/cpuinfo)
    huge=$(rd /sys/kernel/mm/transparent_hugepage/enabled | sed 's/.*\[\(.*\)\].*/\1/')
    for f in /sys/class/power_supply/*/type; do
        [ "$(rd "$f")" = Mains ] && { [ "$(rd "${f%type}online")" = 1 ] && power=mains || power=battery; }
    done
    [ -e /.dockerenv ] || [ -e /run/.containerenv ] && virt="${virt:+$virt, }container" ;;
MINGW*|MSYS*)
    "$T/tool" system | tr -d '\r' > "$T/system" || die "cannot read the system data. Use the MSYS2 UCRT64 shell and its compiler"
    si() { sed -n "s/^$1=//p" "$T/system"; }
    SYS=Windows KERNEL="build $(si build)" os=$(si os) cpu=$(si cpu) phys=$(si cores) logical=$(si logical)
    freq=$(si mhz) freq=${freq:+$freq MHz (nominal)} ram=$(mib "$(si ram)") page=$(si page) feat=$(si feat) power=$(si power)
    l1=$(kib "$(si l1)") l2=$(kib "$(si l2)") l3=$(kib "$(si l3)")
    gov=$(powercfg.exe -getactivescheme 2>/dev/null | tr -d '\r' | sed -n 's/.*(\(.*\)).*/\1/p')
    # The hypervisor bit is also set on a computer that uses Hyper-V or the security functions of Windows.
    [ "$(si hypervisor)" = 1 ] && case $(si model) in *[Vv]irtual*|*VMware*|*KVM*|*QEMU*|*HVM*) virt='virtual machine' ;; *) virt='no, but a hypervisor is active' ;; esac ;;
Darwin)
    os="$(sw_vers -productName) $(sw_vers -productVersion) ($(sw_vers -buildVersion))"
    cpu=$(sc machdep.cpu.brand_string) phys=$(sc hw.physicalcpu) logical=$(sc hw.logicalcpu) ram=$(mib "$(sc hw.memsize)")
    p=''                                                   # Apple processors have two or three types of cores
    for i in 0 1 2 3; do n=$(sc hw.perflevel$i.physicalcpu) && p="${p:+$p + }$n $(sc hw.perflevel$i.name)"; done
    case $p in *+*) phys="$phys ($p)" ;; esac
    l1=$(kib "$(sc hw.perflevel0.l1dcachesize || sc hw.l1dcachesize)") l2=$(kib "$(sc hw.perflevel0.l2cachesize || sc hw.l2cachesize)") l3=$(kib "$(sc hw.l3cachesize)")
    f=$(sc hw.cpufrequency_max) && [ -n "$f" ] && freq="$((f / 1000000)) MHz"
    [ "$(sc kern.hv_vmm_present)" = 1 ] && virt='virtual machine'
    [ "$(sc hw.optional.avx2_0)" = 1 ] && feat='avx2'
    [ "$(sc hw.optional.arm64)" = 1 ] && feat='asimd'
    [ "$(sc sysctl.proc_translated)" = 1 ] && virt="${virt:+$virt, }Rosetta"
    case $(pmset -g batt 2>/dev/null) in *'AC Power'*) power=mains ;; *'Battery Power'*) power=battery ;; esac ;;
OpenBSD)
    os="OpenBSD $KERNEL" cpu=$(sc hw.model) logical=$(sc hw.ncpuonline) ram=$(mib "$(sc hw.physmem)")
    f=$(sc hw.cpuspeed); [ -n "$f" ] && freq="$f MHz (now)"
    [ "$(sc hw.smt)" = 0 ] && feat='SMT is off'
    case $(sc hw.sensors.acpiac0.indicator0) in On*) power=mains ;; Off*) power=battery ;; esac ;;
NetBSD)
    os="NetBSD $KERNEL" cpu=$(sc machdep.cpu_brand || sc hw.model) logical=$(sc hw.ncpuonline) ram=$(mib "$(sc hw.physmem64)")
    f=$(sc machdep.cpu.frequency.current || sc machdep.est.frequency.current); [ -n "$f" ] && freq="$f MHz (now)" ;;
*)                                                         # FreeBSD, DragonFly, and others
    os="$SYS $KERNEL"
    [ "$SYS" = FreeBSD ] && os="FreeBSD $(freebsd-version 2>/dev/null || echo "$KERNEL")"
    cpu=$(sc hw.model) logical=${logical:-$(sc hw.ncpu)} phys=$(sc kern.smp.cores)
    m=$(sc hw.physmem64 || sc hw.physmem); ram=$(mib "$m")
    f=$(sc dev.cpu.0.freq_levels | awk '{ sub("/.*", "", $1); print $1 }'); f=${f:-$(sc hw.cpuspeed)}; [ -n "$f" ] && freq="$f MHz"
    virt=$(sc kern.vm_guest); [ "$virt" = none ] && virt='no'
    case $(sc hw.acpi.acline) in 1) power=mains ;; 0) power=battery ;; esac ;;
esac
clean() { printf '%s' "$1" | tr ',|\t\n' '    ' | sed 's/  */ /g; s/^ //; s/ $//'; }
os=$(clean "${os:-$SYS $KERNEL}") cpu=$(clean "${cpu:-$ARCH}") NOTE=$(clean "$NOTE")
logical=${logical:-1}
load() { if [ -n "$EXE" ]; then "$T/tool" load; return; fi; uptime | sed 's/.*load average[s]*: *//; s/,/ /g' | awk '{ print $1 }'; }
# The load value is an average of one minute: after "make", it is high for a short time.
i=0
busy() { awk -v a="$1" -v n="$logical" 'BEGIN { exit !(a + 0 > (n > 12 ? n / 16 : 0.7)) }'; }
while busy "$(load)" && [ $i -lt 24 ]; do
    [ $i = 0 ] && echo "Waiting until the computer is idle (2 minutes at most)" >&2
    sleep 5; i=$((i + 1))
done
load0=$(load)
ver() { "$@" 2>&1 | tr -d '\r' | sed -n 1p; }
have() { command -v "$1" > /dev/null 2>&1; }
version=$(ver "$LOGAMI" -V)
stamp=$(date -u +%Y%m%d-%H%M)
NAME=$(printf '%s-%s-%s-%s' "$SYS" "$ARCH" "$cpu" "$stamp" | tr 'A-Z' 'a-z' | sed 's/([a-z]*)//g; s/[^a-z0-9]/-/g; s/--*/-/g')
MD=$T/report.md CSV=$T/report.csv
: > "$T/errors"; : > "$T/skipped"
fail() { echo "FAILED: $*" >&2; echo "- $*" >> "$T/errors"; }
# A problem with a different tool (for example, an old version without an option) is not a failure of logami.
bad() { case $tool in logami*) fail "$test: $tool, threads $th: $1" ;; *) echo "not measured: $tool: $1" >&2; echo "- $test: $tool: $1" >> "$T/skipped" ;; esac; }
say() { echo "$*" >&2; }

# ---- the measurement ----
echo 'date,system,cpu,cores,test,tool,threads,source_bytes,compressed_bytes,compress_cpu_s,compress_cpu_q1,compress_cpu_q3,compress_s,compress_s_q1,compress_s_q3,compress_kb,decompress_cpu_s,decompress_cpu_q1,decompress_cpu_q3,decompress_s,decompress_s_q1,decompress_s_q3,decompress_kb,checksum' > "$CSV"
# one TEST TOOL THREADS RUNS FILE "COMPRESS" "DECOMPRESS": the commands have no spaces in their arguments
one() {
    test=$1 tool=$2 th=$3 n=$4 file=$5 c=$6 d=$7
    say "  $test: $tool, threads $th"
    prog=${c%% *}; [ "$prog" = logami ] && prog=$LOGAMI
    set -f
    # shellcheck disable=SC2086
    if ! x=$("$T/tool" run 0 "$T/packed" "$file" "$prog" ${c#* } 2> "$T/err"); then set +f; bad "compression: $(sed -n 1p "$T/err")"; return; fi
    # shellcheck disable=SC2086
    if ! "$prog" ${d#* } < "$T/packed" 2> "$T/err" | cmp -s - "$file"; then set +f; bad "the text is not the same after decompression"; return; fi
    # shellcheck disable=SC2086
    { [ "$n" = 0 ] || x=$("$T/tool" run "$n" /dev/null "$file" "$prog" ${c#* } 2> "$T/err"); } &&
        y=$("$T/tool" run "$n" /dev/null "$T/packed" "$prog" ${d#* } 2> "$T/err") ||
        { set +f; bad "measurement: $(sed -n 1p "$T/err")"; return; }
    set +f
    ck=$(cksum < "$T/packed" | awk '{ print $1 }')
    echo "$stamp,$os,$cpu,${phys:-?} / $logical,$test,$tool,$th,$(wc -c < "$file" | tr -d ' '),$(wc -c < "$T/packed" | tr -d ' '),$(echo "$x" | tr ' ' ,),$(echo "$y" | tr ' ' ,),$ck" >> "$CSV"
}
set_of_tools() {   # NAME FILE
    for l in 1 3 9; do one "$1" "logami -$l" 1 "$RUNS" "$2" "logami -$l -T1 -c" "logami -d -T1 -c"; done
    have zstd && one "$1" "zstd -3" 1 "$RUNS" "$2" "zstd -q -3 --single-thread -c" "zstd -q -dc"
    [ $ALL = 1 ] || return 0
    have gzip && one "$1" "gzip -6" 1 0 "$2" "gzip -6 -c" "gzip -dc"
    have xz && one "$1" "xz -6" 1 0 "$2" "xz -6 -T1 -c" "xz -T1 -dc"
    have zstd && one "$1" "zstd -19" 1 0 "$2" "zstd -q -19 --single-thread -c" "zstd -q -dc"
    return 0
}

say "Command line tests"
cli=$(LOGAMI=$LOGAMI sh "$ROOT/tests/cli.sh" 2>&1) || fail "command line tests: $(printf '%s\n' "$cli" | sed -n '/^FAILED/p' | head -5 | tr '\n' ' ')"
cli=$(printf '%s\n' "$cli" | tail -1)

say "One thread"
"$T/tool" gen "$ONE" > "$T/one" || die "cannot write the synthetic log"
source_ck=$(cksum < "$T/one" | awk '{ print $1 }')
set_of_tools synthetic "$T/one"
rm -f "$T/one"
for f in "$@"; do set_of_tools "$(clean "$(basename "$f")")" "$f"; done

say "More threads"
"$T/tool" gen "$MANY" > "$T/many" || die "cannot write the synthetic log"
t=1
while :; do
    one threads "logami -3" $t "$RUNS" "$T/many" "logami -3 -T$t -c" "logami -d -T$t -c"
    [ $t -lt "$logical" ] && [ $t -lt 256 ] || break
    t=$((t * 2)); [ $t -gt "$logical" ] && t=$logical; [ $t -gt 256 ] && t=256
done
[ "$(awk -F, '$5 == "threads" { print $9, $24 }' "$CSV" | sort -u | wc -l)" -le 1 ] || fail "the compressed file is not the same for each number of threads"
load1=$(load)

# ---- the report ----
row() { [ -n "$2" ] && echo "| $1 | $(clean "$2") |"; }
{
    echo "# logami on $cpu"
    echo
    echo "**Date:** $(date -u +%Y-%m-%d\ %H:%M) UTC. **Result:** $([ -s "$T/errors" ] && echo 'a test FAILED' || echo 'no failures')."
    [ -n "$NOTE" ] && printf '\n%s\n' "$NOTE"
    printf '\n## System\n\n| Item | Value |\n|---|---|\n'
    row 'Operating system' "$os"; row 'Kernel' "$SYS $KERNEL"; row 'Architecture' "$ARCH"
    row 'CPU' "$cpu"; row 'CPU cores' "${phys:-not known}"; row 'CPU threads' "$logical"
    row 'Maximum CPU frequency' "$freq"; row 'CPU frequency control' "$gov"; row 'CPU functions' "$feat"
    row 'L1 data cache' "$l1"; row 'L2 cache' "$l2"; row 'L3 cache' "$l3"
    row 'Memory' "$ram"; row 'Memory page size' "${page:-$(getconf PAGESIZE 2>/dev/null)} bytes"; row 'Large memory pages' "$huge"
    row 'Virtual machine or container' "$virt"; row 'Power supply' "$power"
    row 'CPU load before and after' "$load0 and $load1"
    printf '\n## Programs\n\n| Item | Value |\n|---|---|\n'
    row logami "$version"; row 'logami program file' "$(wc -c < "$LOGAMI" | tr -d ' ') bytes"
    row 'C compiler on this system' "$(ver $CC --version)"
    [ -r "$ROOT/Makefile" ] && [ "$LOGAMI" = "$ROOT/logami$EXE" ] && row 'Compiler flags' "$(sed -n 's/^CFLAGS = //p' "$ROOT/Makefile") $(sed -n 's/^LTO_CFLAGS = //p' "$ROOT/Makefile")"
    have zstd && row zstd "$(ver zstd --version)"
    [ $ALL = 1 ] && have xz && row xz "$(ver xz --version)"
    [ $ALL = 1 ] && have gzip && row gzip "$(ver gzip --version)"
    row 'Command line tests' "$cli"
    awk -F, -v runs="$RUNS" '
        function mb(b, s) { return s > 0 ? sprintf("%.0f", b / 1e6 / s) : "-" }
        function spread(m, a, b) { return m > 0 ? sprintf("%.0f%%", (b - a) / m * 100) : "-" }
        NR == 1 { next }
        $5 != "threads" {
            if ($5 != last) { last = $5
                printf "\n## One thread: %s (%.0f MB)\n\n", ($5 == "synthetic" ? "synthetic log" : $5), $8 / 1e6
                print "| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |"
                print "|---|---|---|---|---|---|---|---|" }
            one = runs == 1 || $6 ~ /^(gzip|xz|zstd -19)/
            printf "| %s | %.1f | %s | %s | %.0f | %.0f | %s | %s |\n", $6, $8 / $9, mb($8, $10), mb($8, $17), $16 / 1024, $23 / 1024, one ? "one run" : spread($10, $11, $12), one ? "one run" : spread($17, $18, $19) }
        $5 == "threads" {
            if (last != "threads") { last = "threads"; c1 = $13; d1 = $20
                printf "\n## More threads: synthetic log (%.0f MB), level 3\n\n", $8 / 1e6
                print "| Threads | Compress MB/s | Times faster | Decompress MB/s | Times faster | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |"
                print "|---|---|---|---|---|---|---|---|---|" }
            printf "| %d | %s | %.1f | %s | %.1f | %.0f | %.0f | %s | %s |\n", $7, mb($8, $13), c1 / $13, mb($8, $20), d1 / $20, $16 / 1024, $23 / 1024, spread($13, $14, $15), spread($20, $21, $22) }
        END { print "\n## How the values are measured\n"
            print "- Each speed is the median of " runs " or more runs, after one run that is not measured. 1 MB is 1,000,000 bytes of source text."
            print "- One thread: source bytes for each second of CPU time. More threads: source bytes for each second of elapsed time."
            print "- The difference is the range of the middle half of the runs, as a part of the median. If it is large, other programs used the computer."
            print "- The programs read a file that is in memory, and they write to `/dev/null`. Thus the disk has no effect."
            print "- The synthetic log is the same on each system. It has more random values than most logs from computers in operation. Thus its speed and its ratio are usually lower." }' "$CSV" || die "awk cannot make the tables"
    printf '\n## Checksums\n\nThese values must be the same on each system, if the logami version and the log size are the same.\n\n| Data | Bytes | cksum |\n|---|---|---|\n'
    echo "| Synthetic log, one thread | $((ONE * 1000000)) | $source_ck |"
    awk -F, '$6 ~ /^logami/ && ($5 == "synthetic" || $5 == "threads" && !n++) { printf "| %s, %s | %s | %s |\n", $6, ($5 == "threads" ? "log for more threads" : "log for one thread"), $9, $24 }' "$CSV" || die "awk cannot make the table of checksums"
    if [ -s "$T/errors" ]; then printf '\n## Failures\n\n'; cat "$T/errors"; fi
    if [ -s "$T/skipped" ]; then printf '\n## Tools that were not measured\n\n'; cat "$T/skipped"; fi
} > "$MD"
cp "$MD" "$OUT/$NAME.md" && cp "$CSV" "$OUT/$NAME.csv" || die "cannot write the results to $OUT"
say "Results: $OUT/$NAME.md and $NAME.csv"
[ ! -s "$T/errors" ]
