#!/usr/bin/env bash
# Fetch Realtek RTL8822CU USB vendor-driver sources for reference/porting.
#
#   drivers/rtl8822cu/vendor/thales    thales-dis-dr/rtl8822CU (v5.15.8.7)
#   drivers/rtl8822cu/vendor/libc0607  libc0607/rtl88x2cu-20230728
#                                      (monitor + TX-injection patch)
#
# Set FETCH_SDIO_LEGACY=1 to also fetch the old RTL8822CS SDIO tree.
#
# These are Linux vendor drivers; they are NOT buildable on Melis as-is.
# Melis glue lives in drivers/rtl8822cu/port/.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CU_VENDOR="${ROOT_DIR}/drivers/rtl8822cu/vendor"

fetch() {
    local dir="$1" repo="$2"
    if [[ -d "${dir}/.git" ]]; then
        echo ">>> present: ${dir}"
        return
    fi
    if [[ -d "${dir}" ]]; then
        find "${dir}" -mindepth 1 -maxdepth 1 ! -name '.gitkeep' | head -n1 | grep -q . \
            && { echo "!!! ${dir} is not empty; move it away first" >&2; exit 2; }
        rm -rf "${dir}"
    fi
    echo ">>> cloning ${repo}"
    git clone --depth 1 "${repo}" "${dir}"
}

fetch "${CU_VENDOR}/thales"   "https://github.com/thales-dis-dr/rtl8822CU.git"
fetch "${CU_VENDOR}/libc0607" "https://github.com/libc0607/rtl88x2cu-20230728.git"

# Apply our AWDL/throughput tuning patch (idempotent) to the libc0607 tree.
python3 "${ROOT_DIR}/scripts/patch-rtl8822cu-vendor.py"

if [[ "${FETCH_SDIO_LEGACY:-0}" == "1" ]]; then
    CS_VENDOR="${ROOT_DIR}/drivers/rtl8822cs/vendor"
    fetch "${CS_VENDOR}" "https://github.com/openedev/linux-rtl8822cs-wifi.git"
fi

cat <<'MSG'

>>> Next steps (P3):
    1. Read drivers/rtl8822cu/README.md.
    2. Port os_dep/linux/usb_* to Melis using drivers/rtl8822cu/port/.
    3. Keep firmware arrays (hal/rtl8822c/hal8822c_fw.c).
    4. Wire raw monitor/injection for AWDL using the libc0607 patch.

NOTE: GPL-2.0 (thales) / GPL-3.0 (libc0607). Keep license headers;
      review before shipping any binary.
MSG
