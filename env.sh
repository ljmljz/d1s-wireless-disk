#!/usr/bin/env bash
# Source this file to enter the D1s AirDrop development environment:
#   source ./env.sh
#
# It exports paths and loads the Melis SDK helpers (`lunch`, `pack`, `make`).
# Do NOT execute it (bash ./env.sh) - it must be sourced.

if [ "${BASH_SOURCE[0]}" = "${0}" ]; then
    echo "Please source this file:  source ./env.sh" >&2
    exit 1
fi

export PROJECT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export MELIS_DIR="${MELIS_DIR:-${PROJECT_ROOT}/sdk/d1s-melis}"
export AIRDROP_BOARD="${AIRDROP_BOARD:-d1s-wireless-disk}"

# Locate the RISC-V toolchain inside the SDK (version dir may change).
_TOOLCHAIN_GCC="$(find "${MELIS_DIR}/toolchain" -maxdepth 3 -type f \
    -name 'riscv64-unknown-elf-gcc' 2>/dev/null | head -n1)"
if [ -n "${_TOOLCHAIN_GCC}" ]; then
    export TOOLCHAIN_BIN="$(dirname "${_TOOLCHAIN_GCC}")"
    case ":${PATH}:" in
        *":${TOOLCHAIN_BIN}:"*) ;;
        *) export PATH="${TOOLCHAIN_BIN}:${PATH}" ;;
    esac
fi
unset _TOOLCHAIN_GCC

# Project helper scripts (build.sh / pack.sh / flash.sh).
case ":${PATH}:" in
    *":${PROJECT_ROOT}/scripts:"*) ;;
    *) export PATH="${PROJECT_ROOT}/scripts:${PATH}" ;;
esac

if [ -f "${MELIS_DIR}/melis-env.sh" ]; then
    # shellcheck disable=SC1090
    source "${MELIS_DIR}/melis-env.sh" >/dev/null 2>&1 || true
else
    echo "[env] WARN: Melis SDK not found at ${MELIS_DIR}" >&2
    echo "      run ./scripts/fetch-sdk.sh first" >&2
fi

echo "[env] PROJECT_ROOT = ${PROJECT_ROOT}"
echo "[env] MELIS_DIR    = ${MELIS_DIR}"
echo "[env] TOOLCHAIN    = ${TOOLCHAIN_BIN:-<not found>}"
echo "[env] BOARD        = ${AIRDROP_BOARD}"
echo "[env] Next:  cd \"\$MELIS_DIR\" && lunch ${AIRDROP_BOARD} && make -j\$(nproc)"
