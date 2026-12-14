#!/usr/bin/env bash
# Flash the packed image to the D1s board.
#
# Usage:
#   ./scripts/flash.sh fel [image.img]   # FEL + SPI NOR (default image from out/)
#   ./scripts/flash.sh info              # print flashing options
#
# PhoenixSuit (Windows) is the vendor-supported path; this script only handles
# the Linux FEL flow. NEVER flash without confirming the board/chip.
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MELIS_DIR="${MELIS_DIR:-${ROOT_DIR}/sdk/d1s-melis}"
BOARD="${AIRDROP_BOARD:-d1s-wireless-disk}"
FEL="${MELIS_DIR}/tools/packtool/sunxi-fel"

usage() {
    cat <<'EOT'
Usage:
  ./scripts/flash.sh info
  ./scripts/flash.sh fel [image.img]

FEL flow:
  1. Put the board into FEL mode (hold BOOT/FEL while resetting, USB to PC).
  2. Run the `fel` command. It writes the image to SPI NOR from offset 0.
  3. Reset the board.
EOT
}

case "${1:-info}" in
    info|"")
        usage
        echo "Default image: ${MELIS_DIR}/out/${BOARD}/melis_${BOARD}_uart0_8Mnor.img"
        ;;
    fel)
        IMG="${2:-${MELIS_DIR}/out/${BOARD}/melis_${BOARD}_uart0_8Mnor.img}"
        [ -x "${FEL}" ] || { echo "sunxi-fel not found: ${FEL}" >&2; exit 2; }
        [ -f "${IMG}" ] || { echo "image not found: ${IMG}" >&2; exit 2; }
        echo ">>> FEL device:"
        "${FEL}" ver
        echo ">>> Writing ${IMG} to SPI NOR (offset 0)..."
        "${FEL}" -p spiflash-write 0 "${IMG}"
        echo ">>> Done. Reset the board."
        ;;
    *)
        usage; exit 1 ;;
esac
