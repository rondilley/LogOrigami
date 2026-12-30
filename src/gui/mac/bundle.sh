#!/bin/sh
# Makes logami.app from the program file.
# usage: bundle.sh PROGRAM logami.app VERSION SOURCE     (SOURCE: the folder src/gui)
test $# = 4 || { sed -n 3p "$0" >&2; exit 2; }
c=$2/Contents
mkdir -p "$c/MacOS" "$c/Resources" &&
# mv gives a new file: macOS can stop a program if its file changes in place
cp "$1" "$c/logami-gui.new" && mv -f "$c/logami-gui.new" "$c/MacOS/logami-gui" && cp "$4/logami.icns" "$c/Resources/logami.icns" &&
sed "s/>VERSION</>$3</" "$4/mac/Info.plist" > "$c/Info.plist" &&
# a signature without a certificate: sufficient for this computer
codesign --force --sign - "$2" && touch "$2"
