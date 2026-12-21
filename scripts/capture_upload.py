#!/usr/bin/env python3
"""Capture one Melis upload without sharing the UART with serial_flash."""
import argparse
import select
import time

from serial_flash import TTY


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log')
    parser.add_argument('-d', '--device', required=True)
    parser.add_argument('--seconds', type=int, default=1200)
    args = parser.parse_args()
    tty = TTY(args.device)
    try:
        deadline = time.monotonic() + args.seconds
        tail = b''
        done = False
        with open(args.log, 'xb', buffering=0) as log:
            while time.monotonic() < deadline:
                if not select.select([tty.fd], [], [], 0.5)[0]:
                    continue
                chunk = tty.read_some(0)
                if not chunk:
                    raise SystemExit('serial device disconnected')
                log.write(chunk)
                text = tail + chunk
                if not done and (b'/Upload -> HTTP/1.1 200' in text or
                                 b'upload TLS shutdown' in text):
                    deadline = time.monotonic() + 4
                    done = True
                tail = text[-32:]
        if not done:
            raise SystemExit('capture ended without upload completion marker')
    finally:
        tty.close()


if __name__ == '__main__':
    main()
