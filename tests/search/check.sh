#!/bin/sh
# Tests of the search and the index with sanitizers. Start it with: make -f maint.mk search-check
# It uses only synthetic data. It does not delete files: the results are in build/SYSTEM/search-check.PID.
cd "$(dirname "$0")/../.." || exit 2
B=${B:-build/$(sh tests/system.sh)}; case $B in /*) ;; *) B=$PWD/$B ;; esac
T=$B/search-check.$$; N=${CHECK_TIME:-60}; P=${PYTHON:-python3}
mkdir "$T" "$T/start" "$T/index" "$T/decode" || exit 2
A=$(command -v setarch) && A="$A -R"                       # Linux: the thread sanitizer needs fixed addresses
"$B/seeds" "$T/start" > "$T/seeds.txt" || exit 2
start() { name=$1; shift; mkdir "$T/$name.d"; (cd "$T/$name.d" && "$@" > "$T/$name.txt" 2>&1; echo "exit $?" >> "$T/$name.txt") & }
start examples "$P" "$PWD/tests/search/examples.py" "$B/logami"
wait                                                       # it has a process for each log, so it runs alone
for i in 1 2; do start san$i "$B/search-san" $i "$N"; start tsan$i $A "$B/search-tsan" $i "$N"; done
start index "$B/cover-index" 1 "$N" 250 "$T/index"
start decode "$B/cover-decode" 1 "$N" 9000 "$T/decode" "$T"/start/*.lgm
wait
bad=0
for i in examples san1 san2 tsan1 tsan2 index decode; do
    if [ "$(tail -n 1 "$T/$i.txt")" = "exit 0" ] && ! grep -qE 'ERROR|WARNING|FAILED' "$T/$i.txt"; then echo "ok      $i: $(tail -n 2 "$T/$i.txt" | head -n 1)"
    else bad=1; echo "FAILED  $i"; head -n 40 "$T/$i.txt"; fi
done
echo "system: $(uname -srm). The results are in $T"
exit $bad
