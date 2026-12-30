#!/bin/sh
# Test of the GTK program: tests/gui/gtk.c, and the start of the real program.
# usage: sh tests/gui/gtk.sh gtk-test logami-gui logami NEW_FOLDER
# It uses a display of its own, with Xvfb. xvfb-run is not necessary: FreeBSD does not have it. To open the windows on your screen, set GTK_TEST_DISPLAY=1.
# On your screen, the test also writes to your clipboard.
test $# = 4 || { sed -n 3p "$0" >&2; exit 2; }
own=
if test -z "$GTK_TEST_DISPLAY"; then
    command -v Xvfb >/dev/null || { echo "gtk.sh: Xvfb is not on this system. Install it, or set GTK_TEST_DISPLAY=1 to use your screen" >&2; exit 2; }
    GTK_TEST_DISPLAY=1 GDK_BACKEND=x11; export GTK_TEST_DISPLAY GDK_BACKEND
    if command -v xvfb-run >/dev/null; then exec xvfb-run -a -s '-screen 0 1400x1000x24' sh "$0" "$@"; fi
    own=1
fi
test=$1 gui=$2 cli=$3 dir=$4 bad=0
# The file dialog of GTK, not that of the desktop. Text and pictures without the graphics card.
GDK_DEBUG=no-portals GSK_RENDERER=cairo LC_ALL=${LC_ALL:-C.UTF-8}; export GDK_DEBUG GSK_RENDERER LC_ALL
mkdir "$dir" && dir=$(cd "$dir" && pwd) || exit 2           # the XDG folders must have a full path
if test -n "$own"; then
    # Xvfb selects a free display and writes its number to the file.
    Xvfb -displayfd 3 -screen 0 1400x1000x24 -nolisten tcp 3> "$dir/display" > "$dir/xvfb.log" 2>&1 & x=$!
    trap 'kill $x 2>/dev/null' EXIT; trap 'exit 1' HUP INT TERM
    n=0; while ! test -s "$dir/display" && test $n -lt 100; do sleep .1; n=$((n + 1)); done
    test -s "$dir/display" || { echo "gtk.sh: Xvfb does not start:" >&2; cat "$dir/xvfb.log" >&2; exit 2; }
    DISPLAY=:$(cat "$dir/display"); export DISPLAY
    # This display has no session. GLib then starts a D-Bus that can stop at each time, and that stops the test with SIGTERM.
    DBUS_SESSION_BUS_ADDRESS=disabled: GSETTINGS_BACKEND=memory; export DBUS_SESSION_BUS_ADDRESS GSETTINGS_BACKEND
fi
XDG_DATA_HOME=$dir/data XDG_CONFIG_HOME=$dir/config; export XDG_DATA_HOME XDG_CONFIG_HOME      # not those of the user
# The groups run at the same time. Each one has its own folder.
groups='compress folder exists damage cancel search main' pids=
for g in $groups; do "$test" "$cli" "$dir/$g" $g > "$dir/$g.log" 2>&1 & pids="$pids $!"; done
for p in $pids; do wait $p || bad=1; done
for g in $groups; do echo "-- $g"; grep -vE '^MESA|^libEGL|is not a recognized feature' "$dir/$g.log"; done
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
# The worker writes a different name over "--worker", and FreeBSD then shows that name for a long command line. "--progress" stays.
w=; n=0; while test -z "$w" && test $n -lt 100; do sleep .1; n=$((n + 1)); w=$(pgrep -P $p -f -- --progress); done
# Before the first temporary file, the worker possibly still loads its libraries.
n=0; while ! ls "$dir/start" | grep -q 'big\.log\.lgm\..*tmp$' && test $n -lt 100; do sleep .1; n=$((n + 1)); done
test -n "$w" && kill -STOP $w && kill -9 $p; sleep .5
if test -n "$w" && ! kill -0 $w 2>/dev/null; then say 0 "the worker stops with the program"; else say 1 "the worker stops with the program"; test -z "$w" || kill -9 $w; fi
rm -f "$dir/start/big.log" "$dir/cancel/cancel/big.log"          # 500 MB, made by the test
test $bad = 0 && echo "the graphical program: correct" || echo "the graphical program: ERRORS"
exit $bad
