#!/usr/bin/env bash
# Fetch the Realtek RTL8822CU Bluetooth firmware used by the USB-HCI transport.
#
# The Wi-Fi firmware is embedded in the vendor driver C arrays and is handled
# separately (see drivers/rtl8822cu/firmware/README.md).  This script only
# downloads the BT controller patch that rtl8822cu_bt_download_fw() feeds to
# the controller through HCI opcode 0xfc20.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEST="$ROOT/drivers/rtl8822cu/firmware"
FW="$DEST/rtl8822cu_fw.bin"
LIC="$DEST/LICENCE.rtlwifi_firmware.txt"

FW_URL="${BT_FW_URL:-https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/rtl_bt/rtl8822cu_fw.bin}"
LIC_URL="${BT_FW_LICENCE_URL:-https://raw.githubusercontent.com/RPi-Distro/firmware-nonfree/master/LICENCE.rtlwifi_firmware.txt}"
FW_SHA256="${BT_FW_SHA256:-bb8b1221b62749baebfa3e60271d6d90b1db5e3a480e3255be82c9fb58fe9577}"

FORCE=0
[ "${1:-}" = "--force" ] && FORCE=1

mkdir -p "$DEST"

fetch() {
    local url="$1" out="$2"
    if [ -s "$out" ] && [ "$FORCE" -eq 0 ]; then
        echo "keep  $out"
        return
    fi
    echo "fetch $url"
    curl -fL --retry 3 --connect-timeout 20 -o "$out.tmp" "$url"
    mv "$out.tmp" "$out"
}

fetch "$FW_URL" "$FW"
fetch "$LIC_URL" "$LIC"

if command -v sha256sum >/dev/null 2>&1; then
    got="$(sha256sum "$FW" | awk '{print $1}')"
    if [ -n "$FW_SHA256" ] && [ "$got" != "$FW_SHA256" ]; then
        echo "error: $FW sha256 mismatch" >&2
        echo "  expected $FW_SHA256" >&2
        echo "  got      $got" >&2
        exit 1
    fi
fi

echo "ok: $(wc -c < "$FW") bytes -> $FW"
