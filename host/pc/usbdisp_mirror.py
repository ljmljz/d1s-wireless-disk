#!/usr/bin/env python3
"""M3 prototype: capture the Windows desktop and stream RGB565 frames to D1s.

Requires Pillow + numpy (local bring-up helper; the packaged agent will be C++).
Usage:
  python host/pc/usbdisp_mirror.py --source screen --fps 10 --seconds 30
  python host/pc/usbdisp_mirror.py --source bars --fps 15 --seconds 10
"""
import argparse
import struct
import sys
import time
import zlib

import numpy as np
from PIL import Image, ImageGrab

import usbdisp_tool as ut

W, H = 800, 480
FRAME_BYTES = W * H * 2
MSG_VIDEO_FRAME = 0x0003


def bgra_to_rgb565(img: Image.Image) -> bytes:
    rgb = np.asarray(img.convert("RGB"), dtype=np.uint16)
    r = rgb[:, :, 0] >> 3
    g = rgb[:, :, 1] >> 2
    b = rgb[:, :, 2] >> 3
    px = (r << 11) | (g << 5) | b
    return px.astype("<u2").tobytes()


def grab_frame(source: str) -> bytes:
    if source == "bars":
        x = np.linspace(0, 255, W, dtype=np.uint16)[None, :]
        y = np.linspace(0, 255, H, dtype=np.uint16)[:, None]
        r = np.broadcast_to(x, (H, W))
        g = np.broadcast_to(y, (H, W))
        b = ((x + y) // 2).astype(np.uint16)
        px = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        return px.astype("<u2").tobytes()
    img = ImageGrab.grab()
    if img.size != (W, H):
        img = img.resize((W, H), Image.BILINEAR)
    return bgra_to_rgb565(img)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source", choices=["screen", "bars"], default="screen")
    ap.add_argument("--fps", type=float, default=10.0)
    ap.add_argument("--seconds", type=float, default=20.0)
    ap.add_argument("--frames", type=int, default=0)
    ap.add_argument("--no-ack", action="store_true")
    args = ap.parse_args()

    dev = ut.Device()
    # Request video mode (ignored by M1/M2 firmware beyond logging).
    payload = struct.pack("<BBBBHH", 1, int(args.fps), 0, 50, 0, 0)
    ut.request(dev, ut.MSG_SET_MODE, payload)
    print("device ready; streaming %s at %.1f fps" % (args.source, args.fps))

    period = 1.0 / max(args.fps, 0.1)
    start = time.perf_counter()
    deadline = start + args.seconds
    frame_id = 0
    sent_bytes = 0
    ack_times = []
    dropped = 0
    while (frame_id < args.frames) if args.frames else (time.perf_counter() < deadline):
        t0 = time.perf_counter()
        raw = grab_frame(args.source)
        t1 = time.perf_counter()
        frame_id += 1
        hdr = struct.pack("<IHHIIIIII", ut.MAGIC, ut.VERSION, MSG_VIDEO_FRAME,
                          frame_id & 0xFFFFFFFF, len(raw), 0, frame_id, 0, 0)
        data = hdr + raw
        assert len(data) % 512 != 0, "wire transfer must not be a multiple of 512"
        dev.write(data)
        t2 = time.perf_counter()
        sent_bytes += len(raw)
        if not args.no_ack:
            typ, seq, a0, a1, pl = ut.recv_packet(dev)
            t3 = time.perf_counter()
            if typ != 0x8003:
                print("unexpected ack type 0x%04x" % typ)
                break
            if len(pl) >= 16:
                fseq, shown, drop, recv_ms = struct.unpack_from("<IIII", pl, 0)
                dropped = drop
                if not shown:
                    print("frame %d not shown (drop=%d)" % (frame_id, drop))
            ack_times.append(t3 - t2)
        else:
            t3 = t2
        if frame_id % 10 == 0 or frame_id == 1:
            now = time.perf_counter()
            el = now - start
            print("frame %4d  grab=%5.1fms usb=%5.1fms%s  avg_fps=%4.1f  avg_MBps=%4.1f  drop=%d" %
                  (frame_id, (t1 - t0) * 1000, (t2 - t1) * 1000,
                   (" ack=%4.1fms" % (ack_times[-1] * 1000)) if ack_times else "",
                   frame_id / el, sent_bytes / el / 1e6, dropped))
        sleep = period - (time.perf_counter() - (t0 if args.no_ack else t3))
        if sleep > 0:
            time.sleep(sleep)
    el = time.perf_counter() - start
    print("done: %d frames in %.2fs -> %.1f fps, %.1f MB/s" %
          (frame_id, el, frame_id / el, sent_bytes / el / 1e6))
    dev.close()


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print("ERROR:", exc, file=sys.stderr)
        sys.exit(1)
