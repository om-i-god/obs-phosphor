#!/bin/sh
# Build Phosphor and install it for the current user (macOS).
# Restart OBS afterwards (Cmd-Q, then reopen), then: right-click any source > Filters > + > Phosphor.
set -e
cd "$(dirname "$0")/.."
[ -d deps/obs-studio ] || sh tools/fetch-deps.sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build build -j2
DEST="$HOME/Library/Application Support/obs-studio/plugins"
mkdir -p "$DEST"
rm -rf "$DEST/phosphor.plugin"
cp -R build/phosphor.plugin "$DEST/"
codesign --force --deep --sign - "$DEST/phosphor.plugin" >/dev/null 2>&1 || true
echo "installed -> $DEST/phosphor.plugin  (restart OBS, then a source's Filters > + > Phosphor)"
