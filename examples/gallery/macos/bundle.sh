#!/bin/sh
set -eu
binary=${1:?Pass the path to the vui-gallery executable}
test -x "$binary"
app="$(dirname "$binary")/Vui Gallery.app"
mkdir -p "$app/Contents/MacOS"
install -m 644 "$(dirname "$0")/Info.plist" "$app/Contents/Info.plist"
install -m 755 "$binary" "$app/Contents/MacOS/vui-gallery"
codesign --force --sign - "$app"
printf '%s\n' "$app"
