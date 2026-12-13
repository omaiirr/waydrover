#!/usr/bin/env bash
# Runs INSIDE the build container (Ubuntu 22.04, glibc 2.35 — the AppImage
# glibc floor). Builds Waydrover + shim, then bundles with linuxdeploy
# (core + Qt plugin, both fetched as official continuous AppImages).
set -euo pipefail

SRC="${SRC:-/src}"
WORK="${WORK:-/build}"
APPDIR="$WORK/AppDir"

echo ">> building (Qt $(qmake6 -v 2>/dev/null | grep -o 'Qt [0-9.]*' || echo '?'))"
cmake -S "$SRC" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "$WORK/build" -j"$(nproc)"
ctest --test-dir "$WORK/build" --output-on-failure

echo ">> assembling AppDir"
rm -rf "$APPDIR"
cmake --install "$WORK/build" --prefix "$APPDIR/usr"
cp "$SRC/packaging/appimage/waydrover.desktop" "$APPDIR/waydrover.desktop"
cp "$SRC/packaging/appimage/waydrover.png" "$APPDIR/waydrover.png"

echo ">> fetching linuxdeploy + qt plugin"
mkdir -p /tmp/tools
wget -q -O /tmp/tools/linuxdeploy-x86_64.AppImage \
    https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage
wget -q -O /tmp/tools/linuxdeploy-plugin-qt-x86_64.AppImage \
    https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage
chmod +x /tmp/tools/*.AppImage
printf '#!/bin/sh\nexec env APPIMAGE_EXTRACT_AND_RUN=1 /tmp/tools/linuxdeploy-x86_64.AppImage "$@"\n' \
    > /tmp/tools/linuxdeploy
printf '#!/bin/sh\nexec env APPIMAGE_EXTRACT_AND_RUN=1 /tmp/tools/linuxdeploy-plugin-qt-x86_64.AppImage "$@"\n' \
    > /tmp/tools/linuxdeploy-plugin-qt
chmod +x /tmp/tools/linuxdeploy /tmp/tools/linuxdeploy-plugin-qt
export PATH="/tmp/tools:/usr/lib/qt6/bin:$PATH"
export APPIMAGE_EXTRACT_AND_RUN=1

echo ">> bundling Qt + creating AppImage"
cd "$WORK"
linuxdeploy --appdir "$APPDIR" \
    -e "$APPDIR/usr/bin/waydrover" \
    -d "$APPDIR/waydrover.desktop" \
    -i "$APPDIR/waydrover.png" \
    --plugin qt \
    --output appimage

mkdir -p "$SRC/dist"
chmod 777 "$SRC/dist"
cp -v "$WORK"/*.AppImage "$SRC/dist/"
echo ">> done:"
ls -lh "$SRC/dist/"*.AppImage
