#!/usr/bin/env bash
# Host dependency setup for building the D1s Melis 4.0 SDK on Debian/Ubuntu.
# Requires sudo (will prompt for password).
set -euo pipefail

if [[ "$(id -u)" -ne 0 ]]; then
    SUDO=sudo
else
    SUDO=
fi

if ! command -v apt-get >/dev/null 2>&1; then
    echo "This script targets Debian/Ubuntu (apt-get). Install the equivalents manually:" >&2
    echo "  build-essential git cmake python3 bison flex bc libncurses5-dev \\" >&2
    echo "  autoconf automake libtool patchutils gawk texinfo gperf zlib1g-dev libexpat-dev" >&2
    exit 1
fi

echo ">>> Installing host build dependencies..."
$SUDO apt-get update
$SUDO apt-get install -y \
    build-essential git cmake curl wget ca-certificates python3 python3-pip \
    autoconf automake autotools-dev libtool patchutils \
    bison flex gawk texinfo gperf bc \
    libmpc-dev libmpfr-dev libgmp-dev zlib1g-dev libexpat-dev \
    libncurses5-dev libncursesw5-dev device-tree-compiler \
    dosfstools mtools parted rsync unzip

# 32-bit runtime is needed by the Allwinner `pack`/`dragon` binaries.
if [[ "$(uname -m)" == "x86_64" ]]; then
    echo ">>> Enabling i386 multiarch for Allwinner pack tools..."
    $SUDO dpkg --add-architecture i386
    $SUDO apt-get update
    $SUDO apt-get install -y libc6:i386 libncurses5:i386 libstdc++6:i386 lib32z1
fi

echo ">>> Host dependencies installed."
