#!/usr/bin/env bash
# Fetch the Allwinner D1s Melis 4.0 SDK and its RISC-V toolchain submodule.
#
# Layout produced:
#   sdk/d1s-melis/                      <- SDK (Kbuild, emodules, projects, ...)
#   sdk/d1s-melis/toolchain/            <- RISC-V toolchain (git submodule)
#
# Override with env vars if the upstream mirrors move:
#   MELIS_REPO=... MELIS_BRANCH=... MELIS_DIR=... ./scripts/fetch-sdk.sh
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SDK_DIR="${MELIS_DIR:-${ROOT_DIR}/sdk/d1s-melis}"
MELIS_REPO="${MELIS_REPO:-https://github.com/DongshanPI/D1s-Melis.git}"
MELIS_BRANCH="${MELIS_BRANCH:-master}"
DEPTH="${MELIS_DEPTH:-1}"

mkdir -p "${ROOT_DIR}/sdk"

if [[ -d "${SDK_DIR}/.git" ]]; then
    echo ">>> SDK already present: ${SDK_DIR}"
    echo ">>> Updating submodules (toolchain)..."
    git -C "${SDK_DIR}" submodule sync --recursive
    git -C "${SDK_DIR}" submodule update --init --depth "${DEPTH}" --recursive
else
    echo ">>> Cloning Melis SDK: ${MELIS_REPO} (${MELIS_BRANCH})"
    git clone --depth "${DEPTH}" --branch "${MELIS_BRANCH}" \
        "${MELIS_REPO}" "${SDK_DIR}"
    echo ">>> Fetching toolchain submodule..."
    git -C "${SDK_DIR}" submodule update --init --depth "${DEPTH}" --recursive
fi

# The toolchain submodule may itself host the compiler under a versioned dir.
echo ">>> Looking for riscv64-unknown-elf-gcc..."
GCC_BIN="$(find "${SDK_DIR}/toolchain" -type f -name 'riscv64-unknown-elf-gcc' 2>/dev/null | head -n1 || true)"
if [[ -n "${GCC_BIN}" ]]; then
    "${GCC_BIN}" --version | head -n1
    echo ">>> Toolchain OK: ${GCC_BIN}"
else
    echo "!!! Toolchain not found under ${SDK_DIR}/toolchain" >&2
    echo "    The upstream toolchain submodule may have changed." >&2
    echo "    Place a riscv64-unknown-elf toolchain under ${ROOT_DIR}/toolchain/ and set TOOLCHAIN_DIR." >&2
    exit 2
fi

echo ">>> Done."
