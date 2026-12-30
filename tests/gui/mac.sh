#!/bin/sh
# Test of the Cocoa program: tests/gui/mac.m, and the start of the real program.
# usage: sh tests/gui/mac.sh mac-test logami.app logami NEW_FOLDER
# The test deletes nothing. NEW_FOLDER keeps a log of approximately 500 MB.
# macOS has no virtual display, so the windows open on your screen for a short time. Start it in a session with a screen.
test $# = 4 || { sed -n 3p "$0" >&2; exit 2; }
full() { echo "$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; }
test=$(full "$1") app=$(full "$2") cli=$(full "$3") bad=0; gui=$app/Contents/MacOS/logami-gui
mkdir "$4" && dir=$(full "$4") || exit 2
# The groups run at the same time. Each one has its own folder.
groups='compress folder exists damage cancel search main quit' pids=
for g in $groups; do "$test" "$cli" "$dir/$g" $g > "$dir/$g.log" 2>&1 & pids="$pids $!"; done
for p in $pids; do wait $p || bad=1; done
for g in $groups; do echo "-- $g"; cat "$dir/$g.log"; done
say() { if test "$1" = 0; then echo "ok   $2"; else echo "BAD  $2"; bad=1; fi; }
# Waits for the end of process $1, 20 seconds at most
ends() { n=0; while kill -0 $1 2>/dev/null; do n=$((n + 1)); test $n -lt 200 || { kill -9 $1; return 1; }; sleep .1; done; }
worker() { w=; n=0; while test -z "$w" && test $n -lt 100; do sleep .1; n=$((n + 1)); w=$(pgrep -P $1 -f -- --worker); done; test -n "$w"; }

LOGAMI_GUI_CONF=$dir/start.conf; export LOGAMI_GUI_CONF
printf 'close_when_done 1\nlevel 1\n' > "$LOGAMI_GUI_CONF"
codesign --verify --strict "$app"; say $? "logami.app: the signature"
plutil -lint -s "$app/Contents/Info.plist"; say $? "logami.app: Info.plist"
mkdir "$dir/start" && cp "$dir/main/main/a.log" "$dir/start/a.log"; say $? "the small log is there"
"$gui" --worker -c "$dir/start/a.log" | "$cli" -dc | cmp -s - "$dir/start/a.log"; say $? "--worker: the command line program"
(cd "$dir/start" && exec "$gui" --add-here a.log) & ends $!; say $? "the program stops after the work"
"$cli" -1 -c "$dir/start/a.log" | cmp -s - "$dir/start/a.log.lgm"; say $? "--add-here: the same bytes as logami"
mkdir "$dir/extract" && cp "$dir/start/a.log.lgm" "$dir/extract/a.log.lgm" && ln -s "$gui" "$dir/link" && { "$dir/link" --extract-here "$dir/extract/a.log.lgm" & ends $!; } && cmp -s "$dir/extract/a.log" "$dir/start/a.log"; say $? "start with a link: --extract-here"

# The worker must stop if the program stops, also if it is in a pause. Level 9 with one thread gives sufficient time.
printf 'level 9\nthreads 1\n' > "$LOGAMI_GUI_CONF"
for how in work pause; do
    ln "$dir/cancel/cancel/big.log" "$dir/start/$how.log" || bad=1
    "$gui" --add-here "$dir/start/$how.log" & p=$!
    worker $p && { test $how = work || kill -STOP $w; } && kill -9 $p; sleep .5
    test -n "$w" && ! kill -0 $w 2>/dev/null; say $? "the worker stops with the program: $how"
done
pgrep -f "$dir" > /dev/null; test $? = 1; say $? "no process of the test stays"
test $bad = 0 && echo "the graphical program: correct" || echo "the graphical program: ERRORS"
exit $bad
