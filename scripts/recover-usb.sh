#!/usr/bin/env bash
# Recover VirtualBox guest USB (OHCI) after a controller/driver hang
# without rebooting the VM. The board's debug UART is a CH343/CDC-ACM dongle
# (1a86:55d3) attached to the OHCI controller in this VM.
#
# Usage: sudo ./scripts/recover-usb.sh
#
# Tries, in order:
#   1. load cdc_acm and rebind the VirtualBox OHCI driver (unbind/bind)
#   2. remove + PCI rescan the virtual OHCI controller
#   3. print what to replug in the VirtualBox Devices -> USB menu
# Disconnects all peripherals on that controller. Stop serial I/O first.
set -u
set -o pipefail

if [ "$(id -u)" -ne 0 ]; then
    echo "请用 sudo 运行: sudo $0" >&2
    exit 1
fi

SERIAL_USB="1a86:55d3"
serial_link=/dev/serial/by-id/usb-1a86_USB_Single_Serial_5D01155887-if00
LOG_TAG="[recover-usb]"

say() { printf '%s %s\n' "$LOG_TAG" "$*"; }

usb_controllers() {
    local d=/sys/bus/pci/devices/0000:00:06.0
    [[ -r $d/class && $(<"$d/class") == 0x0c0310 &&
       $(<"$d/vendor") == 0x106b && $(<"$d/device") == 0x003f ]] && basename "$d"
}

show_status() {
    say "lsusb:"
    timeout 5 lsusb 2>&1 | sed 's/^/    /' || say "  lsusb timed out/failed"
    say "serial nodes: $(ls /dev/ttyACM* /dev/ttyUSB* 2>/dev/null | tr '\n' ' ' || true)"
    say "serial dongle present: $(timeout 5 lsusb -d "$SERIAL_USB" 2>/dev/null | head -n1 || true)"
}

serial_ok() {
    [[ -c $serial_link ]] && \
        timeout 5 lsusb -d "$SERIAL_USB" >/dev/null 2>&1
}

rebind_controller() {
    local bdf="$1" drv_path drv
    drv_path=/sys/bus/pci/drivers/ohci-pci
    drv=ohci-pci
    say "$bdf: unbind/bind $drv"
    if [[ -L $drv_path/$bdf ]]; then
        timeout 5 bash -c 'echo "$1" > "$2/unbind"' _ "$bdf" "$drv_path" || say "unbind failed"
    fi
    sleep 1
    timeout 5 bash -c 'echo "$1" > "$2/bind"' _ "$bdf" "$drv_path" || say "bind failed"
    sleep 1
}

deep_reset_controller() {
    local bdf="$1"
    say "$bdf: remove + PCI rescan"
    timeout 5 bash -c "echo 1 > '/sys/bus/pci/devices/$bdf/remove'" 2>/dev/null || true
    sleep 1
    timeout 5 bash -c "echo 1 > /sys/bus/pci/rescan" 2>/dev/null || true
    sleep 2
}

say "开始恢复 USB（$(date '+%F %T')）"
show_status
# The USB device node and lsusb entry can stay stale after an OHCI hang, so
# `serial_ok` alone cannot prove the controller is alive.  Allow forcing the
# unbind/bind + PCI rescan path with FORCE_RECOVER=1.
if [[ -z ${FORCE_RECOVER:-} ]] && serial_ok; then
    say "串口已经在，无需恢复（如控制器仍 hang，请用 FORCE_RECOVER=1 强制恢复）"
    exit 0
fi

if [[ $(systemd-detect-virt --vm) != oracle ]]; then
    say "仅适用于当前 VirtualBox 虚拟机，停止操作"
    exit 2
fi
controllers=$(usb_controllers)
if [ -z "$controllers" ]; then
    say "未找到 PCI USB 控制器（PCI 设备本身可能掉了）；尝试 PCI rescan"
    timeout 5 bash -c 'echo 1 > /sys/bus/pci/rescan' 2>/dev/null || true
    sleep 2
    controllers=$(usb_controllers)
fi
[[ -n $controllers ]] || { say "未找到匹配的 VirtualBox OHCI"; exit 2; }
if ! block=$(find -H "/sys/bus/pci/devices/$controllers" -type d -name block -print -quit) || [[ -n $block ]]; then
    say "控制器下有块设备，请先安全移除 USB 存储"
    exit 2
fi
say "USB 控制器: $controllers（同控制器的 USB 外设将暂时断开）"

say "--- 阶段 1: OHCI 驱动 unbind/bind ---"
timeout 5 modprobe cdc_acm || true
for bdf in $controllers; do
    rebind_controller "$bdf"
done
timeout 5 udevadm settle 2>/dev/null || true
sleep 1
show_status
if serial_ok; then
    say "恢复成功（阶段 1）"
    exit 0
fi

say "--- 阶段 2: PCI 控制器 remove/rescan ---"
for bdf in $controllers; do
    deep_reset_controller "$bdf"
done
timeout 5 udevadm settle 2>/dev/null || true
sleep 2
show_status
if serial_ok; then
    say "恢复成功（阶段 2）"
    exit 0
fi

say "仍未恢复。请在 VirtualBox 窗口菜单 Devices -> USB 里把串口 dongle（1a86:55d3 / QinHeng USB Single Serial）取消勾选再勾选，或重新插拔一次 USB 串口线；然后再运行本脚本。"
say "如 dmesg 有 USB/OHCI/EHCI 错误，请保留最后 100 行用于排查：sudo dmesg | tail -n 120"
exit 2
