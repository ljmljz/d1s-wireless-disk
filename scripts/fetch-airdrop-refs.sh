#!/usr/bin/env bash
# Fetch AirDrop/AWDL reference implementations into third_party/ (read-only refs).
#
#   owl        - AWDL link layer in C (seemoo-lab/owl, GPL-3.0)
#   opendrop   - AirDrop protocol in Python (seemoo-lab/opendrop, GPL-3.0)
#   esp32drop  - AirDrop on ESP32-S3 (s-iwaki-d/ESP32Drop, 0BSD)
#   esp-owl    - OWL port to ESP32 (archef2000/esp-owl)
#   nekodrop   - native AirDrop on Windows, GPL-2.0, high-throughput reference
#
# These are references only. Do NOT copy GPL code into this project unless the
# resulting binary is also GPL-compatible. Document any reuse.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TP_DIR="${ROOT_DIR}/third_party"
mkdir -p "${TP_DIR}"

clone_ref() {
    local name="$1" repo="$2" ref="${3:-master}"
    local dst="${TP_DIR}/${name}"
    if [[ -d "${dst}/.git" ]]; then
        echo ">>> ${name} already present"
    else
        echo ">>> Cloning ${name}: ${repo}"
        git clone --depth 1 --branch "${ref}" "${repo}" "${dst}"
    fi
}

clone_ref owl       https://github.com/seemoo-lab/owl.git            master
clone_ref opendrop  https://github.com/seemoo-lab/opendrop.git       master
clone_ref esp32drop https://github.com/s-iwaki-d/ESP32Drop.git       main
clone_ref esp-owl   https://github.com/archef2000/esp-owl.git        main
clone_ref nekodrop  https://github.com/zheznanohana/nekodrop.git     main

echo ">>> AirDrop references ready in ${TP_DIR}"
