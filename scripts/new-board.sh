#!/usr/bin/env bash
# Create a SEPARATE Melis project for LCPI-PC-F133.
#   projects/d1s-wireless-disk  (new, ours)
#   projects/d1s-nezha          (base, never modified)
#
# Board wiring:
#   - SDC0 / TF socket -> removable SD card (storage), detect PF6
#   - SDC1 -> disabled (on-board TL8189FQB2 Wi-Fi)
#   - USB1 host -> RTL8822CU USB Wi-Fi module
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MELIS_DIR="${MELIS_DIR:-${ROOT_DIR}/sdk/d1s-melis}"
BASE_BOARD="${BASE_BOARD:-d1s-nezha}"
BOARD="${BOARD:-d1s-wireless-disk}"

[ "${BOARD}" != "${BASE_BOARD}" ] || { echo "refusing to modify the base board" >&2; exit 2; }

SRC="${MELIS_DIR}/projects/${BASE_BOARD}"
DST="${MELIS_DIR}/projects/${BOARD}"
[ -d "${SRC}" ] || { echo "base board not found: ${SRC} (run fetch-sdk.sh)" >&2; exit 2; }

if [ -e "${DST}" ] && [ "${FORCE:-0}" != "1" ]; then
    echo ">>> ${DST} already exists (set FORCE=1 to recreate)"
else
    rm -rf "${DST}"
    cp -a "${SRC}" "${DST}"
    echo ">>> Created ${DST} from ${BASE_BOARD} (base left untouched)"
fi

python3 - "${DST}/configs" "${BASE_BOARD}" <<'PY'
import pathlib, re, sys

cfg_dir = pathlib.Path(sys.argv[1])
files = sorted(cfg_dir.glob("sys_config*.fex"))
patched = []

def bounds(text, header):
    start = text.index(header)
    nxt = text.find("\n[", start + len(header))
    end = len(text) if nxt == -1 else nxt + 1
    return start, end

def set_key(sec, header, key, value, commented=False):
    line = f"{';' if commented else ''}{key} = {value}"
    pat = re.compile(r'(?m)^[ \t]*;?[ \t]*' + re.escape(key) + r'[ \t]*=.*\n?')
    sec = pat.sub('', sec)
    return sec.replace(header, header + "\n" + line, 1)

def del_keys(sec, keys):
    for k in keys:
        sec = re.sub(r'(?m)^[ \t]*;?[ \t]*' + re.escape(k) + r'[ \t]*=.*\n?', '', sec)
    return sec

def comment_keys(sec, keys):
    for k in keys:
        sec = re.sub(r'(?m)^[ \t]*(' + re.escape(k) + r'[ \t]*=.*)$', r';\1', sec)
    return sec

for path in files:
    text = path.read_text(errors="ignore")
    if "[sdc0]" not in text:
        continue

    # [sdcard_global]: card0 only, removable SD card (not internal)
    if "[sdcard_global]" in text:
        s, e = bounds(text, "[sdcard_global]")
        sec = set_key(text[s:e], "[sdcard_global]", "used_card_no", "0x01")
        sec = set_key(sec, "[sdcard_global]", "internal_card", "0x00")
        text = text[:s] + sec + text[e:]

    # [sdc0]: TF socket as a normal removable SD card
    s, e = bounds(text, "[sdc0]")
    sec = set_key(text[s:e], "[sdc0]", "sdc0_used", "1")
    sec = set_key(sec, "[sdc0]", "bus-width", "4")
    sec = del_keys(sec, ["non-removable", "cap-sdio-irq",
                         "keep-power-in-suspend", "ignore-pm-notify"])
    text = text[:s] + sec + text[e:]

    # [sdc0det_para]: card detect on PF6
    if "[sdc0det_para]" in text:
        s, e = bounds(text, "[sdc0det_para]")
        sec = set_key(text[s:e], "[sdc0det_para]", "detect_pin",
                      "port:PF6<0><1><1><default>")
        text = text[:s] + sec + text[e:]
    else:
        s, e = bounds(text, "[sdc0]")
        text = text[:e] + "[sdc0det_para]\ndetect_pin = port:PF6<0><1><1><default>\n\n" + text[e:]

    # [sdc1]: disable controller + leave PG0..PG5 un-muxed
    if "[sdc1]" in text:
        s, e = bounds(text, "[sdc1]")
        sec = set_key(text[s:e], "[sdc1]", "sdc1_used", "1", commented=True)
        sec = comment_keys(sec, ["bus-width", "sdc1_clk", "sdc1_cmd", "sdc1_d0",
                                 "sdc1_d1", "sdc1_d2", "sdc1_d3"])
        text = text[:s] + sec + text[e:]

    # [usbc1]: keep USB1 host enabled for RTL8822CU
    if "[usbc1]" in text:
        s, e = bounds(text, "[usbc1]")
        sec = set_key(text[s:e], "[usbc1]", "usb_used", "1")
        sec = set_key(sec, "[usbc1]", "usb_port_type", "1")
        text = text[:s] + sec + text[e:]

    path.write_text(text)
    patched.append(path.name)

print("patched:", ", ".join(patched) if patched else "(none)")
PY


# Enable lwIP + mbedTLS in the new board's defconfig for AirDrop TCP/TLS.
python3 - "${DST}/configs/defconfig" <<'PY2'
import pathlib, re, sys
p = pathlib.Path(sys.argv[1])
if not p.exists():
    raise SystemExit(0)
text = p.read_text(errors="ignore")
if "CONFIG_NETWORK is not set" in text:
    text = text.replace("# CONFIG_NETWORK is not set", "CONFIG_NETWORK=y")
elif not re.search(r"(?m)^CONFIG_NETWORK=", text):
    text += "\nCONFIG_NETWORK=y\n"
for key in ("CONFIG_LWIP", "CONFIG_MBEDTLS"):
    if not re.search(r"(?m)^" + key + "=", text):
        text = re.sub(r"(?m)^# " + key + " is not set\n?", "", text)
        text += key + "=y\n"
p.write_text(text)
PY2

echo ">>> Project: ${DST}"
echo ">>> Base ${BASE_BOARD} was not modified."
echo ">>> SDC0/TF = removable SD card (PF6 detect); SDC1/on-board Wi-Fi disabled; USB1 host on."
