#!/usr/bin/env bash
# Pack the built Melis output into a flashable image.
#   ./scripts/pack.sh [-a nor|nand|sdcard] [-n 8|16]
# With no arguments, packs the current 16 MiB SPI NOR raw image:
#   pack -a nor -n 16  -> out/<board>/melis_<board>_uart0_16Mnor.fex
set -eo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MELIS_DIR="${MELIS_DIR:-${ROOT_DIR}/sdk/d1s-melis}"
BOARD="${AIRDROP_BOARD:-d1s-wireless-disk}"

[ -f "${MELIS_DIR}/melis-env.sh" ] || { echo "SDK missing: run ./scripts/fetch-sdk.sh" >&2; exit 2; }

cd "${MELIS_DIR}"
# melis-env.sh / pack tools reference optional CONFIG_* vars; nounset must stay off.
# shellcheck disable=SC1091
source melis-env.sh >/dev/null 2>&1 || true
lunch "${BOARD}" >/dev/null 2>&1 || true
echo ">>> Packing board=${BOARD} $*"
if [ "$#" -eq 0 ]; then
    pack -a nor -n 16
else
    pack "$@"
fi

OUT_DIR="${MELIS_DIR}/out/${BOARD}"
if [ -d "${OUT_DIR}" ]; then
    echo ">>> Images:"
    find "${OUT_DIR}" -maxdepth 2 -type f -name '*.img' -printf '    %p (%k KB)\n'
fi
