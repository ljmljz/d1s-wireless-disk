#!/usr/bin/env python3
"""Flash LCPI-PC-F133 SD-card boot image through FEL (online raw SD write).

The board's FEL boot ROM cannot write the SD card, so this script:
  1. Builds helper tools if needed:
       - xfel (from github.com/xboot/xfel, into out/tools/xfel)
       - SD-SPI payload (scripts/fel_sd -> out/tools/sd_spi.bin)
  2. xfel ddr f133  (DDR init; note this clobbers SRAM 0x20000!)
  3. xfel write payload to 0x20000 (must be after ddr init)
  4. For each region: copy data to DDR 0x40000000, put 9 xu32 params at
     0x30000, xfel exec 0x20000, check result @0x30010 == 0.

Default is full card layout:
  boot0@16, pkg@32800, MBR@40960, bootA@73728, bootB@79872,
  env@86016, env-redund@86024, ROOTFS@86032
Use --pkg-only to rewrite just melis_pkg_nor.fex to 32800/73728/79872.

After writing, the SD card is left in SPI mode: power-cycle the board
(cold reset) before booting from it.

NOTE: current boards boot from SPI NOR (16 MiB, full image written with
`scripts/flash.sh fel` / `xfel spinor write`). SD boot0 has been cleared so
this SD bootcard layout is legacy/maintenance only; it does not update NOR.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SDK = os.path.join(ROOT, 'sdk', 'd1s-melis')
OUT = os.path.join(SDK, 'out', 'd1s-wireless-disk', 'image')
TOOLS = os.path.join(ROOT, 'out', 'tools')
XFEL_SRC = os.path.join(TOOLS, 'xfel')
XFEL_BIN = os.path.join(XFEL_SRC, 'xfel')
PAYLOAD_BIN = os.path.join(TOOLS, 'sd_spi.bin')

LBA_PKG_CS = 32800
LBA_BOOT0 = 16
LBA_MBR = 40960
LBA_BOOTA = 73728
LBA_BOOTB = 79872
LBA_ENV = 86016
LBA_ENVR = 86024
LBA_ROOTFS = 86032


def log(*a, **kw):
    print(*a, **kw, flush=True)


def run(cmd, timeout=240, cwd=None, check=True):
    log('[run]', ' '.join(cmd))
    r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, text=True, timeout=timeout)
    if r.stdout.strip():
        # xfel progress lines are long; keep only tail-ish useful output
        out = r.stdout.strip()
        log('  ' + out[-1200:])
    if r.stderr.strip():
        log('  err: ' + r.stderr.strip()[-1000:])
    if check and r.returncode != 0:
        raise SystemExit('command failed (rc=%d): %r' % (r.returncode, cmd))
    return r


def find_toolchain_gcc():
    cand = os.environ.get('TOOLCHAIN_BIN', '')
    if cand:
        p = os.path.join(cand, 'riscv64-unknown-elf-gcc')
        if os.path.exists(p):
            return p
    tc = os.path.join(SDK, 'toolchain')
    if os.path.isdir(tc):
        for dirpath, _, files in os.walk(tc):
            if 'riscv64-unknown-elf-gcc' in files:
                return os.path.join(dirpath, 'riscv64-unknown-elf-gcc')
    return shutil.which('riscv64-unknown-elf-gcc') or ''


def build_payload():
    log('[tools] building SD SPI payload ->', PAYLOAD_BIN)
    os.makedirs(TOOLS, exist_ok=True)
    gcc = find_toolchain_gcc()
    if not gcc:
        raise SystemExit('riscv64-unknown-elf-gcc not found (source env.sh first)')
    inc = os.path.join(XFEL_SRC, 'payloads', 'd1_f133', 'spi', 'include')
    if not os.path.isdir(inc):
        raise SystemExit('xfel payload headers missing: ' + inc)
    src = os.path.join(ROOT, 'scripts', 'fel_sd')
    elf = os.path.join(TOOLS, 'sd_spi.elf')
    objcopy = os.path.join(os.path.dirname(gcc), 'riscv64-unknown-elf-objcopy')
    tmp_bin = PAYLOAD_BIN + '.tmp'
    run([gcc, '-march=rv64gvxthead', '-mabi=lp64d', '-mcmodel=medany',
         '-ffreestanding', '-O3', '-fno-stack-protector', '-I' + inc,
         '-T', os.path.join(src, 'link.ld'), '-nostdlib',
         os.path.join(src, 'start.S'), os.path.join(src, 'sd.c'), '-lgcc',
         '-o', elf])
    run([objcopy, '-O', 'binary', elf, tmp_bin])
    os.replace(tmp_bin, PAYLOAD_BIN)
    log('[tools] payload size:', os.path.getsize(PAYLOAD_BIN))


def find_libusb_include():
    # Prefer system pkg-config; fall back to sibling rtl-wireless-disk tree.
    r = subprocess.run(['pkg-config', '--cflags', 'libusb-1.0'],
                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    if r.returncode == 0 and r.stdout.strip():
        return r.stdout.strip().split()
    for cand in [
        os.path.join(ROOT, '..', 'rtl-wireless-disk', 'third_party', 'libusb', 'include', 'libusb-1.0'),
        '/usr/include/libusb-1.0',
    ]:
        if os.path.exists(os.path.join(cand, 'libusb.h')):
            return ['-I' + cand]
    return None


def build_xfel():
    log('[tools] xfel missing, fetching/building xfel...')
    os.makedirs(TOOLS, exist_ok=True)
    if not os.path.isfile(os.path.join(XFEL_SRC, 'Makefile')):
        run(['git', 'clone', '--depth', '1',
             'https://github.com/xboot/xfel.git', XFEL_SRC], timeout=120)
    # Make bulk transfers tolerate slow SD writes (10000ms -> 600000ms).
    felc = os.path.join(XFEL_SRC, 'fel.c')
    s = open(felc).read()
    s = s.replace('&bytes, 10000)', '&bytes, 600000)')
    open(felc, 'w').write(s)
    inc = find_libusb_include()
    if inc is None:
        raise SystemExit('libusb-1.0 headers not found (install libusb-1.0-0-dev)')
    # Link against the runtime libusb .so if there is no dev symlink.
    libs = []
    for c in ['/lib/x86_64-linux-gnu/libusb-1.0.so.0',
              '/usr/lib/x86_64-linux-gnu/libusb-1.0.so.0',
              '/usr/lib64/libusb-1.0.so.0']:
        if os.path.exists(c):
            libs = [c]
            break
    make_args = ['make', '-j%d' % (os.cpu_count() or 2)]
    if libs:
        make_args += ['INCDIRS=-I. ' + ' '.join(inc), 'LIBS=' + ' '.join(libs)]
    run(make_args, cwd=XFEL_SRC, timeout=180)
    if not os.path.isfile(XFEL_BIN):
        raise SystemExit('xfel build failed')


def ensure_tools():
    # xfel source headers are needed to build our payload; clone first if missing.
    if not os.path.isfile(XFEL_BIN) or not os.path.isdir(
            os.path.join(XFEL_SRC, 'payloads', 'd1_f133', 'spi', 'include')):
        build_xfel()
    else:
        # ensure timeout patch is present
        felc = os.path.join(XFEL_SRC, 'fel.c')
        try:
            s = open(felc).read()
            if '&bytes, 600000)' not in s:
                open(felc, 'w').write(s.replace('&bytes, 10000)', '&bytes, 600000)'))
                run(['make', '-j%d' % (os.cpu_count() or 2)], cwd=XFEL_SRC,
                    timeout=120)
        except OSError:
            pass
    if not os.path.isfile(PAYLOAD_BIN):
        build_payload()


def xfel(args, timeout=300):
    r = subprocess.run([XFEL_BIN] + args, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, text=True, timeout=timeout)
    if r.returncode != 0:
        raise SystemExit('xfel failed: %r\n%s\n%s' %
                         (args, r.stdout, r.stderr))
    return r.stdout.strip()


def rd(name):
    p = os.path.join(args.image_dir, name)
    if not os.path.isfile(p):
        raise SystemExit('missing image file: ' + p)
    data = open(p, 'rb').read()
    log('[img] %-24s %8d bytes' % (name, len(data)))
    return data


def write_region(name, lba, data, payload_addr=0x40000000):
    nsec = (len(data) + 511) // 512
    if len(data) % 512:
        data = data + b'\x00' * (nsec * 512 - len(data))
    fn = os.path.join('/tmp', 'fel_region_%s.bin' % name)
    open(fn, 'wb').write(data)
    log('[flash] %-10s lba=%-6d nsec=%-5d bytes=%d' % (name, lba, nsec, len(data)))
    xfel(['write', hex(payload_addr), fn], timeout=300)
    params = struct.pack('<9I', 1, lba, nsec, payload_addr, 0, 0, 0, 200, 10)
    open('/tmp/fel_params.bin', 'wb').write(params)
    xfel(['write', '0x30000', '/tmp/fel_params.bin'], timeout=60)
    xfel(['exec', '0x20000'], timeout=300)
    res = xfel(['read32', '0x30010'], timeout=60)
    prog = xfel(['read32', '0x30018'], timeout=60)
    log('        result=%s progress=%s' % (res, prog))
    if res != '0x00000000':
        raise SystemExit('SD write failed for %s: %s' % (name, res))


def main():
    global args, XFEL_BIN
    ap = argparse.ArgumentParser(description='FEL online SD-card flashing for LCPI-PC-F133')
    ap.add_argument('--image-dir', default=OUT, help='packed image directory')
    ap.add_argument('--xfel', default=XFEL_BIN, help='xfel binary (auto-built if missing)')
    ap.add_argument('--pkg-only', action='store_true',
                    help='only write melis_pkg_nor.fex to 32800/bootA/bootB')
    ap.add_argument('--full', action='store_true',
                    help='write full SD layout (default unless --pkg-only)')
    args = ap.parse_args()
    XFEL_BIN = args.xfel

    ensure_tools()
    log('[step] FEL DDR init f133')
    xfel(['ddr', 'f133'], timeout=60)
    log('[step] write SD payload to SRAM 0x20000 (after DDR init!)')
    xfel(['write', '0x20000', PAYLOAD_BIN], timeout=60)

    pkg = rd('melis_pkg_nor.fex')
    if args.pkg_only:
        for name, lba in [('pkg_cs', LBA_PKG_CS), ('pkg_bootA', LBA_BOOTA),
                          ('pkg_bootB', LBA_BOOTB)]:
            write_region(name, lba, pkg)
    else:
        mbr = rd('sunxi_mbr_card.fex')
        boot0 = rd('boot0_card.fex')
        env = rd('env.fex')
        rootfs = rd('data_udisk.fex')
        write_region('mbr0', 0, mbr[:1024])
        write_region('mbr20M', LBA_MBR, mbr)
        write_region('boot0', LBA_BOOT0, boot0)
        write_region('pkg_cs', LBA_PKG_CS, pkg)
        write_region('pkg_bootA', LBA_BOOTA, pkg)
        write_region('pkg_bootB', LBA_BOOTB, pkg)
        write_region('env', LBA_ENV, env)
        write_region('envr', LBA_ENVR, env)
        write_region('rootfs', LBA_ROOTFS, rootfs)

    log('')
    log('ALL WRITTEN OK. Cold power-cycle the board (SD card is in SPI mode).')
    log('Do not use a warm watchdog reset for the first boot after writing.')


if __name__ == '__main__':
    main()
