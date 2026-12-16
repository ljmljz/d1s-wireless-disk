#!/usr/bin/env python3
import os, sys, time, termios, fcntl, struct, zlib, select, argparse

def die(msg):
    print('ERROR:', msg, flush=True)
    sys.exit(1)

class TTY:
    def __init__(self, path, baud=115200):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
        self.set_baud(baud)
        self.buf = b''

    def set_baud(self, baud):
        speed = getattr(termios, 'B%d' % baud)
        attrs = termios.tcgetattr(self.fd)
        attrs[0] = 0
        attrs[1] = 0
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] = 0
        attrs[4] = speed
        attrs[5] = speed
        attrs[6][termios.VMIN] = 0
        attrs[6][termios.VTIME] = 0
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        termios.tcflush(self.fd, termios.TCIOFLUSH)
        self.buf = b''

    def read_some(self, timeout=0.05):
        r, _, _ = select.select([self.fd], [], [], timeout)
        if not r:
            return b''
        try:
            d = os.read(self.fd, 4096)
        except BlockingIOError:
            return b''
        return d

    def wait_for(self, marker, timeout=5.0):
        if isinstance(marker, str):
            marker = marker.encode()
        end = time.time() + timeout
        while time.time() < end:
            d = self.read_some(0.05)
            if d:
                self.buf += d
                sys.stdout.buffer.write(d)
                sys.stdout.buffer.flush()
                if marker in self.buf:
                    return self.buf
            if not d and self.buf and len(self.buf) > 200000:
                self.buf = self.buf[-100000:]
        return None

    def read_byte(self, timeout=2.0):
        end = time.time() + timeout
        while time.time() < end:
            if self.buf:
                c = self.buf[:1]
                self.buf = self.buf[1:]
                return c
            d = self.read_some(0.02)
            if d:
                self.buf += d
        return None

    def read_ack(self, timeout=5.0):
        end = time.time() + timeout
        while time.time() < end:
            if self.buf:
                c = self.buf[:1]
                self.buf = self.buf[1:]
                if c in (b'A', b'N'):
                    return c
                continue
            d = self.read_some(0.02)
            if d:
                self.buf += d
        return None

    def write(self, data):
        os.write(self.fd, data)

    def close(self):
        os.close(self.fd)

def main():
    ap = argparse.ArgumentParser(description='Upload melis_pkg_nor.fex over UART0 to a running D1s Melis board')
    ap.add_argument('image', nargs='?', default='/mnt/workspace/d1s-wireless-disk/sdk/d1s-melis/out/d1s-wireless-disk/image/melis_pkg_nor.fex')
    ap.add_argument('-d', '--device', default=None)
    ap.add_argument('-b', '--baud', type=int, default=1500000)
    args = ap.parse_args()

    data = open(args.image, 'rb').read()
    if len(data) == 0 or len(data) % 512:
        die('image size must be non-zero and multiple of 512')
    crc = zlib.crc32(data) & 0xffffffff
    print('image=%s size=%d crc=%08x' % (args.image, len(data), crc), flush=True)

    dev = args.device
    if not dev:
        import glob
        cands = sorted(glob.glob('/dev/ttyACM*')) + sorted(glob.glob('/dev/ttyUSB*'))
        if not cands:
            die('no serial device (/dev/ttyACM* or /dev/ttyUSB*) found')
        # prefer existing default if present
        dev = '/dev/ttyACM0' if '/dev/ttyACM0' in cands else cands[0]
    t = TTY(dev, 115200)
    # Try to get a prompt and issue sfw.
    t.write(b'\n')
    time.sleep(0.3)
    t.buf = b''
    # drain
    while t.read_some(0.02):
        pass
    t.write(b'sfw\n')
    if not t.wait_for('SFW_READY', 2.0):
        die('no SFW_READY from board (firmware has no sfw command, or serial port busy)')
    time.sleep(0.15)

    t.set_baud(args.baud)
    t.write(b'SFW1' + struct.pack('<II', len(data), crc))
    r = t.read_byte(5.0)
    if r != b'H':
        die('header not accepted: %r (is sfw supported by this firmware?)' % (r,))

    seq = 0
    off = 0
    t0 = time.time()
    while off < len(data):
        part = data[off:off + 1024]
        padded = part + b'\x00' * (1024 - len(part))
        seq_le = struct.pack('<I', seq)
        fcrc = zlib.crc32(seq_le + padded) & 0xffffffff
        frame = b'SFW1' + seq_le + padded + struct.pack('<I', fcrc)
        ok = False
        for attempt in range(8):
            t.write(frame)
            r = t.read_ack(5.0)
            if r == b'A':
                ok = True
                break
            if r == b'N':
                continue
        if not ok:
            die('chunk %d failed' % seq)
        off += len(part)
        seq += 1
        if seq % 32 == 0 or off >= len(data):
            dt = time.time() - t0
            print('\rupload %d/%d bytes (%.0f%%) %.1f KB/s' % (
                off, len(data), 100.0 * off / len(data),
                off / 1024.0 / max(dt, 0.001)), end='', flush=True)
    print(flush=True)
    if not t.wait_for('SFW_DONE', 60.0):
        die('no SFW_DONE after upload')
    print('\nSFW done; waiting for reboot...', flush=True)
    t.set_baud(115200)
    t.wait_for('enter app_entry', 20.0)
    t.close()

if __name__ == '__main__':
    main()
