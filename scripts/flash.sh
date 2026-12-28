#!/usr/bin/env bash
# Flash the packed 16 MiB SPI NOR image to the D1s/F133 board via FEL + xfel.
#
# Usage:
#   ./scripts/flash.sh info              # print flashing options
#   ./scripts/flash.sh fel [image.fex]   # FEL + SPI NOR raw image (default 16M image)
#
# The default/current boot medium is the 16 MiB SPI NOR (XM25QH128DHIQU).
# Always use the raw full image melis_<board>_uart0_16Mnor.fex, NOT the
# PhoenixCard .img (it starts with IMAGEWTY and is not a raw NOR image).
# NEVER flash without confirming the board/chip.
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MELIS_DIR="${MELIS_DIR:-${ROOT_DIR}/sdk/d1s-melis}"
BOARD="${AIRDROP_BOARD:-d1s-wireless-disk}"
XFEL="${ROOT_DIR}/out/tools/xfel/xfel"

usage() {
    cat <<'EOT'
Usage:
  ./scripts/flash.sh info
  ./scripts/flash.sh fel [image.fex]

FEL flow (Linux):
  1. Put the board into FEL mode:
       - running shell: send `reboot efex`, or
       - hold BOOT/FEL while resetting/powering on; USB0 connects to PC.
     Check that lsusb shows 1f3a:efe8.
  2. Run `./scripts/flash.sh fel` (uses xfel spinor write 0 <16M image>).
  3. Reset/power-cycle the board; it boots from SPI NOR.
EOT
}

case "${1:-info}" in
    info|"")
        usage
        echo "xfel:          ${XFEL}"
        echo "Default image: ${MELIS_DIR}/out/${BOARD}/melis_${BOARD}_uart0_16Mnor.fex"
        ;;
    fel)
        IMG="${2:-${MELIS_DIR}/out/${BOARD}/melis_${BOARD}_uart0_16Mnor.fex}"
        [ -x "${XFEL}" ] || { echo "xfel not found: ${XFEL} (build the FEL tools first; see DEBUG.md)" >&2; exit 2; }
        [ -f "${IMG}" ] || { echo "image not found: ${IMG}; run ./scripts/pack.sh -a nor -n 16 first" >&2; exit 2; }
        echo ">>> FEL device:"
        "${XFEL}" version
        echo ">>> SPI NOR:"
        "${XFEL}" spinor
        echo ">>> Writing ${IMG} to SPI NOR (offset 0)..."
        "${XFEL}" spinor write 0 "${IMG}"
        echo ">>> Done. Reset/power-cycle the board."
        ;;
    *)
        usage; exit 1 ;;
esac
