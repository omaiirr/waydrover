#!/usr/bin/env bash
# Build the Waydrover AppImage.
#
# The AppImage is built inside an Ubuntu 22.04 container so the glibc
# floor is 2.35 — new enough for every distro of the last ~4 years
# (Ubuntu 22.04+, Debian 12+, Fedora 37+...), old enough to be widely
# compatible. Building on a rolling-release host (Arch/CachyOS) would
# pin the floor to that host's glibc and exclude most distros.
#
# Usage:  packaging/appimage/build-appimage.sh
# Output: dist/Waydrover-*.AppImage
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

if command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1; then
    echo ">> building AppImage in ubuntu:22.04 container (glibc 2.35 floor)"
    docker run --rm \
        -v "$ROOT:/src" -w /build \
        ubuntu:22.04 \
        bash -euc '
            apt-get update -qq
            DEBIAN_FRONTEND=noninteractive apt-get install -qq -y \
                build-essential cmake qt6-base-dev libgl1-mesa-dev \
                patchelf file desktop-file-utils wget fuse libfuse2 > /dev/null
            bash /src/packaging/appimage/build-in-container.sh
        '
else
    echo ">> docker unavailable; building with host toolchain (glibc floor = host)"
    echo "   For a wide-compat AppImage, install docker and re-run."
    SRC="$ROOT" WORK="$(mktemp -d)" bash "$ROOT/packaging/appimage/build-in-container.sh"
fi
