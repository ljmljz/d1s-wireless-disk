#!/usr/bin/env bash
# Install a udev rule granting non-root access to Allwinner FEL devices
# (VID:PID 1f3a:efe8) so xfel/sunxi-fel can be run without sudo.
set -euo pipefail

RULE_FILE="/etc/udev/rules.d/99-allwinner-fel.rules"

sudo tee "${RULE_FILE}" >/dev/null <<'EOF'
# Allwinner FEL mode (D1/D1s/F133 and other sunxi SoCs)
SUBSYSTEM=="usb", ATTR{idVendor}=="1f3a", ATTR{idProduct}=="efe8", MODE="0666", GROUP="plugdev"
EOF

sudo udevadm control --reload-rules
sudo udevadm trigger --subsystem-match=usb --attr-match=idVendor=1f3a --attr-match=idProduct=efe8 || true
sudo udevadm trigger --subsystem-match=usb || true
sudo udevadm settle || true

# If the device is already enumerated, make sure its node is accessible.
for devpath in /sys/bus/usb/devices/*; do
    [ -f "${devpath}/idVendor" ] || continue
    vid="$(cat "${devpath}/idVendor" 2>/dev/null || true)"
    pid="$(cat "${devpath}/idProduct" 2>/dev/null || true)"
    [ "${vid}" = "1f3a" ] && [ "${pid}" = "efe8" ] || continue

    dev="$(cat "${devpath}/dev")"
    major="${dev%%:*}"
    minor="${dev#*:}"
    for node in /dev/bus/usb/*/*; do
        [ -c "${node}" ] || continue
        if [ "$(stat -c '%t:%T' "${node}" 2>/dev/null)" = "$(printf '%x:%x' "${major}" "${minor}")" ]; then
            sudo chmod 0666 "${node}"
            echo "FEL node ready: ${node}"
        fi
    done
done

echo "Installed ${RULE_FILE}"
ls -l /dev/bus/usb/*/* 2>/dev/null || true
