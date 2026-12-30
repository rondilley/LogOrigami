#!/bin/sh
# Test of the GTK program: tests/gui/gtk.c, and the start of the real program.
# usage: sh tests/gui/gtk.sh gtk-test logami-gui logami NEW_FOLDER
# It uses a display of its own, with Xvfb and xvfb-run. To open the windows on your screen, set GTK_TEST_DISPLAY=1.
# On your screen, the test also writes to your clipboard.
test $# = 4 || { sed -n 3p "$0" >&2; exit 2; }
if test -z "$GTK_TEST_DISPLAY"; then
    command -v Xvfb >/dev/null && command -v xvfb-run >/dev/null || { echo "gtk.sh: Xvfb and xvfb-run are not on this system. Install them, or set GTK_TEST_DISPLAY=1 to use your screen" >&2; exit 2; }
    GTK_TEST_DISPLAY=1 GDK_BACKEND=x11; export GTK_TEST_DISPLAY GDK_BACKEND
    exec xvfb-run -a -s '-screen 0 1400x1000x24' sh "$0" "$@"
fi
test=$1 gui=$2 cli=$3 dir=$4 bad=0
# The file dialog of GTK, not that of the desktop. Text and pictures without the graphics card.
GDK_DEBUG=no-portals GSK_RENDERER=cairo LC_ALL=${LC_ALL:-C.UTF-8}; export GDK_DEBUG GSK_RENDERER LC_ALL
mkdir "$dir" || exit 2
XDG_DATA_HOME=$dir/data XDG_CONFIG_HOME=$dir/config; export XDG_DATA_HOME XDG_CONFIG_HOME      # not those of the user
# The groups run at the same time. Each one has its own folder.
groups='compress folder exists damage cancel search main' pids=
for g in $groups; do "$test" "$cli" "$dir/$g" $g > "$dir/$g.log" 2>&1 & pids="$pids $!"; done
for p in $pids; do wait $p || bad=1; done
for g in $groups; do echo "-- $g"; grep -v MESA-EGL "$dir/$g.log"; done
say() { if test "$1" = 0; then echo "ok   $2"; else echo "BAD  $2"; bad=1; fi; }

LOGAMI_GUI_CONF=$dir/start.conf; export LOGAMI_GUI_CONF
printf 'close_when_done 1\nlevel 1\n' > "$LOGAMI_GUI_CONF"
mkdir "$dir/start" && cp "$dir/main/main/a.log" "$dir/start/a.log"; say $? "the small log is there"
"$gui" --worker -c "$dir/start/a.log" | cmp -s - "$dir/main/main/a.log.lgm"; say $? "--worker: the same bytes as logami"
timeout 20 "$gui" --add-here "$dir/start/a.log"; say $? "the program stops after the work"
"$cli" -1 -c "$dir/start/a.log" | cmp -s - "$dir/start/a.log.lgm"; say $? "--add-here: the same bytes as logami"

# The worker must stop if the program stops, also if it is in a pause. Level 9 with one thread gives sufficient time.
printf 'level 9\nthreads 1\n' > "$LOGAMI_GUI_CONF"
ln "$dir/cancel/cancel/big.log" "$dir/start/big.log"; say $? "the large log is there"
"$gui" --add-here "$dir/start/big.log" & p=$!
w=; n=0; while test -z "$w" && test $n -lt 100; do sleep .1; n=$((n + 1)); w=$(pgrep -P $p -f -- --worker); done
test -n "$w" && kill -STOP $w && kill -9 $p; sleep .5
if test -n "$w" && ! kill -0 $w 2>/dev/null; then say 0 "the worker stops with the program"; else say 1 "the worker stops with the program"; fi
rm -f "$dir/start/big.log" "$dir/cancel/cancel/big.log"          # 500 MB, made by the test
test $bad = 0 && echo "the graphical program: correct" || echo "the graphical program: ERRORS"
exit $bad
