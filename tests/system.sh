#!/bin/sh
# Shows the name of this system, for example linux-x86_64, freebsd-amd64, or windows-x86_64.
# configure, make, and the tests use it, so that they do not mix the files of different systems.
s=$(uname -s) m=$(uname -m)
case $s in
MINGW*|MSYS*|CYGWIN*|Windows*) s=windows ;;                # the name changes with the shell and the Windows version
esac
echo "$s-$m" | tr 'A-Z ' 'a-z-'
