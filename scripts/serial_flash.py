#!/usr/bin/env python3
"""Legacy serial upload of melis_pkg_nor.fex to SD boot slots (LBAs 32800/73728/79872).

Current boards boot from SPI NOR and SD boot0 is cleared; this script does NOT
update the NOR firmware. Use FEL + xfel (`./scripts/flash.sh fel`) for firmware
updates. Keep this only for maintaining/restoring an SD bootcard layout.
"""
import os, sys, time, termios, fcntl, struct, zlib, select, argparse

def die(msg):
    print('ERROR:', msg, flush=True)
    sys.exit(1)

class TTY:
    def __init__(self, path, baud=115200):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
        try:
            fcntl.flock(self.fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            os.close(self.fd)
            die('serial port locked: stop capture or flash first: ' + path)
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

    def drain_quiet(self, quiet=0.005, max_wait=0.05):
        """Discard asynchronous console log lines until the UART is quiet.

        Meanwhile firmware keeps printing [airdropd]/devourer logs on the same
        UART; those bytes can otherwise collide with the single-byte SFW
        ACK/H/N protocol characters and desync the transfer. Returns True if
        any bytes were drained.
        """
        saw = bool(self.buf)
        self.buf = b''
        end = time.time() + max_wait
        last = time.time()
        while time.time() < end:
            d = self.read_some(quiet)
            if d:
                saw = True
                last = time.time()
                continue
            if time.time() - last >= quiet:
                break
        self.buf = b''
        return saw

    def wait_for_burst(self, timeout=6.0, quiet=0.02):
        """Wait for an asynchronous log burst to finish; return its end time."""
        self.buf = b''
        end = time.time() + timeout
        saw = False
        last = time.time()
        while time.time() < end:
            d = self.read_some(0.005)
            if d:
                saw = True
                last = time.time()
            elif saw and time.time() - last >= quiet:
                return time.time(), True
        return time.time(), saw

    def read_ack(self, timeout=5.0, valid=(b'A', b'N')):
        end = time.time() + timeout
        in_line = False
        while time.time() < end:
            if not self.buf:
                d = self.read_some(0.02)
                if d:
                    self.buf += d
                continue
            c = self.buf[:1]
            self.buf = self.buf[1:]
            if in_line:
                if c == b'\n':
                    in_line = False
                continue
            if c in valid:
                return c
            if c in (b'\r', b'\n'):
                continue
            # Start of an asynchronous log line (e.g. ANSI '[' or 'd'...):
            # skip it until newline so embedded A/N letters are ignored.
            in_line = True
        return None

    def read_byte(self, timeout=2.0):
        return self.read_ack(timeout, valid=(b'H',))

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
    # Observe one periodic log burst so the 1.5 Mbaud data phase can be
    # scheduled between 5 s stats bursts (which otherwise corrupt ACKs).
    burst_end, saw_burst = t.wait_for_burst(6.0, 0.02)
    if not saw_burst:
        burst_end = time.time()
    # Try to get a prompt and issue sfw.
    t.write(b'\n')
    time.sleep(0.05)
    t.buf = b''
    t.drain_quiet(0.005, 0.02)
    t.write(b'sfw\n')
    if not t.wait_for('SFW_READY', 2.0):
        die('no SFW_READY from board (firmware has no sfw command, or serial port busy)')
    time.sleep(0.15)

    t.set_baud(args.baud)
    t.drain_quiet()
    t.write(b'SFW1' + struct.pack('<II', len(data), crc))
    r = t.read_byte(5.0)
    if r != b'H':
        die('header not accepted: %r (is sfw supported by this firmware?)' % (r,))

    seq = 0
    off = 0
    t0 = time.time()
    period = 5.1
    next_pause = burst_end + period - 1.2
    while off < len(data):
        now = time.time()
        if now >= next_pause:
            burst_end, _saw = t.wait_for_burst(1.8, 0.015)
            next_pause = burst_end + period - 1.2
        elif t.drain_quiet(0.003, 0.02):
            burst_end = time.time()
            next_pause = burst_end + period - 1.2
        part = data[off:off + 1024]
        padded = part + b'\x00' * (1024 - len(part))
        seq_le = struct.pack('<I', seq)
        fcrc = zlib.crc32(seq_le + padded) & 0xffffffff
        frame = b'SFW1' + seq_le + padded + struct.pack('<I', fcrc)
        ok = False
        for attempt in range(3):
            t.write(frame)
            r = t.read_ack(2.5)
            if r == b'A':
                ok = True
                break
            if r == b'N':
                continue
            # Missing a byte makes the board's polled UART receiver time out
            # after 2 s, emit N and return to the shell.  Restart from shell
            # instead of stalling on retries at the wrong baud rate.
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
