#!/bin/sh
# Builds the installer and the portable zip from a finished GlassDock.exe.
# Usage: installer/build-release.sh <version> <path-to-GlassDock.exe> <output-folder>
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
version=$1
mkdir -p "$3"
out=$(cd "$3" && pwd)
stage=$(mktemp -d)
mkdir "$stage/GlassDock"
x86_64-w64-mingw32-strip -o "$stage/GlassDock/GlassDock.exe" "$2"
cp "$here/README.md" "$here/THIRD-PARTY.txt" "$stage/GlassDock/"
makensis -V2 -DVERSION="$version" -DSTAGE="$stage/GlassDock" \
  -DOUT="$out/GlassDock-$version-setup.exe" "$here/installer/GlassDock.nsi"
printf 'While this file is next to GlassDock.exe, settings are kept in the "data" folder here.\r\n' > "$stage/GlassDock/portable.txt"
rm -f "$out/GlassDock-$version-portable.zip"
(cd "$stage" && python3 -I -m zipfile -c "$out/GlassDock-$version-portable.zip" GlassDock)
rm -rf "$stage"
ls -l "$out"
