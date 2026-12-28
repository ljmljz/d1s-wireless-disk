#!/usr/bin/env bash
# Apply the RTL8852CU AirDrop SDK changes (through experiment 302) to a clean
# D1s Melis SDK fetched by scripts/fetch-sdk.sh.
#
# Kernel/lwIP changes are split by type under patches/:
#   01-melis-kernel.patch      arch/core/filesystem/console/config/linker tweaks
#   02-melis-drivers.patch     SD/CE/USB host driver fixes
#   03-lwip-mbedtls.patch      lwIP/mbedTLS/CE-GCM/GHASH unroll + TLS zero-copy read
#   04-board-project.patch     board configs/kernel.lds/src Makefile/cert
#   05-nor-boot-sd-storage.patch 16 MiB NOR bootA, NOR UDISK -> NORUDISK,
#                               SD bootcard MBR parsing for /mnt/E on NOR boot
#   06-rtl8822cs-sdio.patch    SDIO card detection on SDC0, RTL8822CS build
#                              branch, RAMFS mount for memory-only testing
# All new AirDrop/driver/vendor source files are copied directly from this
# repository instead of being embedded in one huge patch.
#
# After running this script, build directly; do NOT run scripts/new-board.sh
# afterwards (it would recreate the project from the unmodified d1s-nezha
# baseline and discard the patched configs/sources).
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MELIS_DIR="${MELIS_DIR:-${ROOT_DIR}/sdk/d1s-melis}"
PATCH_DIR="${SDK_PATCH_DIR:-${ROOT_DIR}/patches}"
PATCHES=(
    "${PATCH_DIR}/01-melis-kernel.patch"
    "${PATCH_DIR}/02-melis-drivers.patch"
    "${PATCH_DIR}/03-lwip-mbedtls.patch"
)
PROJECT_PATCH="${PATCH_DIR}/04-board-project.patch"
NOR_PATCH="${PATCH_DIR}/05-nor-boot-sd-storage.patch"
RTL8822CS_PATCH="${PATCH_DIR}/06-rtl8822cs-sdio.patch"
EXPECTED_BASE="b289fdae3e6245c3f185259903c91e7db204cfb5"
MARKER_NAME="rtl8852cu-sdk-nor-boot.applied"
PROJECT_DIR="projects/d1s-wireless-disk"
BASE_PROJECT="projects/d1s-nezha"

for f in "${PATCHES[@]}" "${PROJECT_PATCH}" "${NOR_PATCH}" "${RTL8822CS_PATCH}"; do
    [ -f "${f}" ] || { echo "patch not found: ${f}" >&2; exit 2; }
done
if ! git -C "${MELIS_DIR}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    echo "SDK git checkout not found: ${MELIS_DIR} (run ./scripts/fetch-sdk.sh first)" >&2
    exit 2
fi

if command -v sha256sum >/dev/null 2>&1 && [ -f "${PATCH_DIR}/SHA256SUMS" ]; then
    (cd "${ROOT_DIR}" && sha256sum -c patches/SHA256SUMS --quiet) || {
        echo "patch checksum verification failed" >&2
        exit 2
    }
fi

cd "${MELIS_DIR}"
GIT_DIR="$(git rev-parse --git-dir)"
MARKER="${GIT_DIR}/${MARKER_NAME}"

if [ -f "${MARKER}" ] && [ -f "${PROJECT_DIR}/src/main.c" ]; then
    echo ">>> SDK changes already applied (${MARKER})"
    exit 0
fi

HEAD_COMMIT="$(git rev-parse HEAD 2>/dev/null || echo unknown)"
if [ "${HEAD_COMMIT}" != "${EXPECTED_BASE}" ]; then
    echo ">>> Note: SDK HEAD is ${HEAD_COMMIT:0:8}; patches were generated against ${EXPECTED_BASE:0:8}." >&2
    echo ">>> Attempting to apply anyway (will fail cleanly if context differs)." >&2
fi

apply_patch_if_needed() {
    local patch="$1"
    local label
    label="$(basename "${patch}")"
    if git apply --reverse --check --binary "${patch}" >/dev/null 2>&1; then
        echo ">>> Already present: ${label}"
        return 0
    fi
    if ! git apply --check --binary "${patch}"; then
        echo "!!! Cannot apply ${patch}" >&2
        echo "!!! Expected clean SDK base ${EXPECTED_BASE}; use a fresh ./scripts/fetch-sdk.sh checkout." >&2
        return 1
    fi
    echo ">>> Applying ${label}"
    git apply --binary --whitespace=nowarn "${patch}"
}

for patch in "${PATCHES[@]}"; do
    apply_patch_if_needed "${patch}"
done

if [ ! -d "${PROJECT_DIR}" ]; then
    [ -d "${BASE_PROJECT}" ] || {
        echo "base project not found: ${MELIS_DIR}/${BASE_PROJECT}" >&2
        exit 2
    }
    cp -a "${BASE_PROJECT}" "${PROJECT_DIR}"
    echo ">>> Created ${PROJECT_DIR} from ${BASE_PROJECT}"
elif [ ! -f "${PROJECT_DIR}/src/main.c" ]; then
    echo "unexpected existing project: ${MELIS_DIR}/${PROJECT_DIR} (remove it and rerun)" >&2
    exit 2
fi

# new-board.sh rewrites sys_config*.fex through Python, normalizing CRLF to LF.
# Do the same before applying 04-board-project.patch so its context is stable.
python3 - "${PROJECT_DIR}" <<'PY'
import pathlib
import sys

project = pathlib.Path(sys.argv[1])
for path in (project / "configs").glob("sys_config*.fex"):
    data = path.read_bytes()
    if b"\r\n" in data:
        path.write_bytes(data.replace(b"\r\n", b"\n"))
PY

apply_patch_if_needed "${PROJECT_PATCH}"
apply_patch_if_needed "${NOR_PATCH}"
apply_patch_if_needed "${RTL8822CS_PATCH}"

# Copy project sources from the top-level repository tree.  The SDK project
# flattens several top-level directories into src/ and src/airdrop/.
python3 - "${ROOT_DIR}" "${PROJECT_DIR}" <<'PY'
import pathlib
import shutil
import sys

root = pathlib.Path(sys.argv[1])
project = pathlib.Path(sys.argv[2])
src = project / "src"
copied = 0


def copy_file(src_path: pathlib.Path, dst_path: pathlib.Path) -> None:
    global copied
    if not src_path.is_file():
        raise SystemExit(f"missing source file: {src_path}")
    dst_path.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src_path, dst_path)
    copied += 1


def copy_dir_files(src_dir: pathlib.Path, dst_dir: pathlib.Path) -> None:
    if not src_dir.is_dir():
        raise SystemExit(f"missing source directory: {src_dir}")
    for path in sorted(src_dir.iterdir()):
        if path.is_file():
            copy_file(path, dst_dir / path.name)


# AirDrop app + tuning/diagnostics.
copy_dir_files(root / "apps/airdropd/src", src)

# airdrop/bluetooth/storage/ui/webui/wifi component sources are flattened into
# projects/d1s-wireless-disk/src/airdrop/.
for comp_src in sorted((root / "components").glob("*/src")):
    if not comp_src.is_dir():
        continue
    for path in sorted(comp_src.rglob("*")):
        if path.is_file():
            copy_file(path, src / "airdrop" / path.relative_to(comp_src))
copy_file(root / "components/airdrop/include/awdl_rx_reorder.h",
          src / "airdrop/awdl_rx_reorder.h")

# zlib subset used by AirDrop archive.
copy_dir_files(root / "third_party/zlib", src / "airdrop/zlib")

# Standalone RTL8852CU (Kestrel) + legacy RTL8822CU driver glue.
copy_dir_files(root / "drivers/rtl8852cu/bt", src)
for name in ("rtl8852cu_devourer.cpp", "rtl8852cu_devourer.h"):
    copy_file(root / "drivers/rtl8852cu" / name, src / name)
for name in ("rtl8852cu_awdl.c", "rtl8852cu_usb_melis.c",
             "rtl8852cu_usb_melis.h"):
    copy_file(root / "drivers/rtl8852cu/port" / name, src / name)

copy_dir_files(root / "drivers/rtl8822cu/bt", src)
for name in ("rtl8822cu_devourer.cpp", "rtl8822cu_devourer.h"):
    copy_file(root / "drivers/rtl8822cu" / name, src / name)
for name in ("board_led.c", "board_led.h", "serial_upgrade.c",
             "rtl8822cu_awdl.c", "rtl8822cu_usb_melis.c",
             "rtl8822cu_usb_melis.h"):
    copy_file(root / "drivers/rtl8822cu/port" / name, src / name)

# Standalone RTL8822CS (SDIO/Jaguar3) driver and its SDIO firmware.
for name in ("rtl8822cs_devourer.cpp", "rtl8822cs_devourer.h"):
    copy_file(root / "drivers/rtl8822cs" / name, src / name)
for name in ("melis_rx_ring.h", "rtl8822cs_sdio.c", "rtl8822cs_sdio.h",
             "rtl8822cs_sdio_melis.h", "rtl8822cs_os.h",
             "rtl8822cs_awdl.c", "rtl8822cs_bt_melis.c",
             "rtl8822cs_bt_melis.h"):
    copy_file(root / "drivers/rtl8822cs/port" / name, src / name)
for name in ("rtl8822cs_fw.c", "rtl8822cs_fw.h"):
    copy_file(root / "drivers/rtl8822cs/firmware" / name, src / name)

# The Melis compat in.h with IPv6 multicast guards lives in cxx_compat.
copy_file(root / "drivers/rtl8822cu/port/cxx_compat/netinet/in.h",
          src / "compat/netinet/in.h")
copy_file(root / "drivers/rtl8822cu/port/compat/netinet/tcp.h",
          src / "compat/netinet/tcp.h")
for name in ("condition_variable", "mutex", "span", "thread"):
    copy_file(root / "drivers/rtl8822cu/port/cxx_compat" / name,
              src / "cxx_compat" / name)

# Unmodified devourer vendor/C++ core.
devourer_src = root / "third_party/devourer"
for path in sorted(devourer_src.rglob("*")):
    if path.is_file():
        copy_file(path, src / "devourer" / path.relative_to(devourer_src))

# Legacy 8822CU firmware (8852CU BT firmware is embedded in source).
copy_file(root / "drivers/rtl8822cu/firmware/rtl8822cu_fw.bin",
          project / "data/UDISK/rtl8822cu_fw.bin")

print(f">>> Copied {copied} project source/data files from {root}")
PY

touch "${MARKER}"
echo ">>> SDK changes applied successfully."
echo ">>> Next: source env.sh && make build && make pack"
echo ">>> For SD image: ./scripts/pack.sh -a sdcard"
