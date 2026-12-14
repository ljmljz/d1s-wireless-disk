#!/usr/bin/env bash
# Pack the built Melis output into a flashable image.
#   ./scripts/pack.sh [-a nor|nand|card] [-n 8]
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MELIS_DIR="${MELIS_DIR:-${ROOT_DIR}/sdk/d1s-melis}"
BOARD="${AIRDROP_BOARD:-d1s-wireless-disk}"

[ -f "${MELIS_DIR}/melis-env.sh" ] || { echo "SDK missing: run ./scripts/fetch-sdk.sh" >&2; exit 2; }

cd "${MELIS_DIR}"
# shellcheck disable=SC1091
source melis-env.sh >/dev/null 2>&1
lunch "${BOARD}" >/dev/null 2>&1
echo ">>> Packing board=${BOARD}"
pack "$@"

OUT_DIR="${MELIS_DIR}/out/${BOARD}"
if [ -d "${OUT_DIR}" ]; then
    echo ">>> Images:"
    find "${OUT_DIR}" -maxdepth 2 -type f -name '*.img' -printf '    %p (%k KB)\n'
fi
