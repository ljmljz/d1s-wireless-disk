#!/usr/bin/env python3
"""D1s USB Display & AirDrop - WinUSB bring-up tool (Windows, stdlib only).

Usage:
  python host/pc/usbdisp_tool.py ping
  python host/pc/usbdisp_tool.py set-mode <mode> [fps] [theme] [brightness]
  python host/pc/usbdisp_tool.py set-theme <theme> <bg> <speed> <scale>
  python host/pc/usbdisp_tool.py metrics-demo
  python host/pc/usbdisp_tool.py raw <type-hex> [arg0] [arg1]
"""
import ctypes
import struct
import sys
import uuid
import zlib
from ctypes import wintypes

VID, PID = 0x1209, 0xD15A
MAGIC = 0x44533144
VERSION = 1
INTERFACE_GUID = "{D15A0001-1209-4D53-4431-53504C415945}"
EP_OUT, EP_IN = 0x02, 0x81

MSG_PING = 0x0001
MSG_PONG = 0x8001
MSG_SET_MODE = 0x0002
MSG_SET_THEME = 0x0005
MSG_METRICS = 0x0004

GUID = uuid.UUID(INTERFACE_GUID)


class GUID_STRUCT(ctypes.Structure):
    _fields_ = [
        ("Data1", wintypes.DWORD),
        ("Data2", wintypes.WORD),
        ("Data3", wintypes.WORD),
        ("Data4", ctypes.c_ubyte * 8),
    ]


class SP_DEVICE_INTERFACE_DATA(ctypes.Structure):
    _fields_ = [
        ("cbSize", wintypes.DWORD),
        ("InterfaceClassGuid", GUID_STRUCT),
        ("Flags", wintypes.DWORD),
        ("Reserved", ctypes.c_void_p),
    ]


def guid_struct(u):
    b = u.bytes_le
    g = GUID_STRUCT()
    g.Data1, g.Data2, g.Data3 = struct.unpack("<IHH", b[:8])
    for i in range(8):
        g.Data4[i] = b[8 + i]
    return g


DIGCF_PRESENT = 0x2
DIGCF_DEVICEINTERFACE = 0x10
GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
OPEN_EXISTING = 3
FILE_FLAG_OVERLAPPED = 0x40000000
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
PIPE_TRANSFER_TIMEOUT = 3
ERROR_IO_PENDING = 997
WAIT_OBJECT_0 = 0
WAIT_TIMEOUT = 0x102


class OVERLAPPED(ctypes.Structure):
    _fields_ = [
        ("Internal", ctypes.c_size_t),
        ("InternalHigh", ctypes.c_size_t),
        ("Offset", wintypes.DWORD),
        ("OffsetHigh", wintypes.DWORD),
        ("hEvent", wintypes.HANDLE),
    ]

setupapi = ctypes.WinDLL("setupapi", use_last_error=True)
winusb = ctypes.WinDLL("winusb", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

setupapi.SetupDiGetClassDevsW.argtypes = [ctypes.POINTER(GUID_STRUCT), wintypes.LPCWSTR, wintypes.HWND, wintypes.DWORD]
setupapi.SetupDiGetClassDevsW.restype = wintypes.HANDLE
setupapi.SetupDiEnumDeviceInterfaces.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.POINTER(GUID_STRUCT), wintypes.DWORD, ctypes.POINTER(SP_DEVICE_INTERFACE_DATA)]
setupapi.SetupDiEnumDeviceInterfaces.restype = wintypes.BOOL
setupapi.SetupDiGetDeviceInterfaceDetailW.argtypes = [wintypes.HANDLE, ctypes.POINTER(SP_DEVICE_INTERFACE_DATA), ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
setupapi.SetupDiGetDeviceInterfaceDetailW.restype = wintypes.BOOL
setupapi.SetupDiDestroyDeviceInfoList.argtypes = [wintypes.HANDLE]
kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
winusb.WinUsb_Initialize.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.HANDLE)]
winusb.WinUsb_Initialize.restype = wintypes.BOOL
winusb.WinUsb_Free.argtypes = [wintypes.HANDLE]
winusb.WinUsb_SetPipePolicy.argtypes = [wintypes.HANDLE, ctypes.c_ubyte, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
winusb.WinUsb_SetPipePolicy.restype = wintypes.BOOL
winusb.WinUsb_WritePipe.argtypes = [wintypes.HANDLE, ctypes.c_ubyte, ctypes.c_void_p, wintypes.ULONG, ctypes.POINTER(wintypes.ULONG), ctypes.c_void_p]
winusb.WinUsb_WritePipe.restype = wintypes.BOOL
winusb.WinUsb_ReadPipe.argtypes = [wintypes.HANDLE, ctypes.c_ubyte, ctypes.c_void_p, wintypes.ULONG, ctypes.POINTER(wintypes.ULONG), ctypes.c_void_p]
winusb.WinUsb_ReadPipe.restype = wintypes.BOOL
winusb.WinUsb_GetOverlappedResult.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.POINTER(wintypes.ULONG), wintypes.BOOL]
winusb.WinUsb_GetOverlappedResult.restype = wintypes.BOOL
kernel32.CreateEventW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR]
kernel32.CreateEventW.restype = wintypes.HANDLE
kernel32.ResetEvent.argtypes = [wintypes.HANDLE]
kernel32.ResetEvent.restype = wintypes.BOOL
kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
kernel32.WaitForSingleObject.restype = wintypes.DWORD


class Device:
    def __init__(self):
        self.win = None
        self.dev = None
        self._open()

    def _open(self):
        g = guid_struct(GUID)
        hdev = setupapi.SetupDiGetClassDevsW(ctypes.byref(g), None, None, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)
        if hdev == INVALID_HANDLE_VALUE or not hdev:
            raise RuntimeError("SetupDiGetClassDevs failed: %d" % ctypes.get_last_error())
        path = None
        idx = 0
        while True:
            ifd = SP_DEVICE_INTERFACE_DATA()
            ifd.cbSize = ctypes.sizeof(SP_DEVICE_INTERFACE_DATA)
            if not setupapi.SetupDiEnumDeviceInterfaces(hdev, None, ctypes.byref(g), idx, ctypes.byref(ifd)):
                break
            req = wintypes.DWORD(0)
            setupapi.SetupDiGetDeviceInterfaceDetailW(hdev, ctypes.byref(ifd), None, 0, ctypes.byref(req), None)
            buf = ctypes.create_string_buffer(req.value)
            ctypes.c_uint32.from_buffer(buf).value = 8 if ctypes.sizeof(ctypes.c_void_p) == 8 else 6
            if setupapi.SetupDiGetDeviceInterfaceDetailW(hdev, ctypes.byref(ifd), buf, req.value, None, None):
                # SP_DEVICE_INTERFACE_DETAIL_DATA_W: DWORD cbSize; WCHAR DevicePath[] (offset 4).
                path = ctypes.wstring_at(ctypes.addressof(buf) + ctypes.sizeof(wintypes.DWORD))
                break
            idx += 1
        setupapi.SetupDiDestroyDeviceInfoList(hdev)
        if not path:
            raise RuntimeError(
                "no WinUSB device interface %s found.\n"
                "Check: D1s USB0 is connected to the PC and the WinUSB INF is installed/bound "
                "(scripts\\bind-usbdisp.ps1)." % INTERFACE_GUID)
        self.dev = kernel32.CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 3, None,
                                        OPEN_EXISTING, FILE_FLAG_OVERLAPPED, None)
        if self.dev == INVALID_HANDLE_VALUE:
            raise RuntimeError("CreateFileW(%s) failed: %d" % (path, ctypes.get_last_error()))
        self.event = kernel32.CreateEventW(None, True, False, None)
        if not self.event:
            err = ctypes.get_last_error()
            kernel32.CloseHandle(self.dev)
            raise RuntimeError("CreateEventW failed: %d" % err)
        w = wintypes.HANDLE()
        if not winusb.WinUsb_Initialize(self.dev, ctypes.byref(w)):
            err = ctypes.get_last_error()
            kernel32.CloseHandle(self.event)
            kernel32.CloseHandle(self.dev)
            raise RuntimeError("WinUsb_Initialize failed: %d" % err)
        self.win = w
        timeout = wintypes.ULONG(3000)
        winusb.WinUsb_SetPipePolicy(self.win, EP_IN, PIPE_TRANSFER_TIMEOUT, ctypes.sizeof(timeout), ctypes.byref(timeout))
        winusb.WinUsb_SetPipePolicy(self.win, EP_OUT, PIPE_TRANSFER_TIMEOUT, ctypes.sizeof(timeout), ctypes.byref(timeout))

    def close(self):
        if self.win:
            winusb.WinUsb_Free(self.win)
            self.win = None
        if getattr(self, "event", None):
            kernel32.CloseHandle(self.event)
            self.event = None
        if self.dev and self.dev != INVALID_HANDLE_VALUE:
            kernel32.CloseHandle(self.dev)
            self.dev = None

    def _io(self, write, pipe, buf, length):
        ov = OVERLAPPED()
        ov.hEvent = self.event
        kernel32.ResetEvent(self.event)
        written = wintypes.ULONG(0)
        if write:
            ok = winusb.WinUsb_WritePipe(self.win, pipe, ctypes.cast(buf, ctypes.c_void_p),
                                         length, ctypes.byref(written), ctypes.byref(ov))
        else:
            ok = winusb.WinUsb_ReadPipe(self.win, pipe, ctypes.cast(buf, ctypes.c_void_p),
                                        length, ctypes.byref(written), ctypes.byref(ov))
        if not ok:
            err = ctypes.get_last_error()
            if err != ERROR_IO_PENDING:
                raise RuntimeError("WinUsb_%s failed: %d" % ("WritePipe" if write else "ReadPipe", err))
            r = kernel32.WaitForSingleObject(self.event, 4000)
            if r != WAIT_OBJECT_0:
                raise RuntimeError("USB %s wait timeout (wait=%d)" % ("write" if write else "read", r))
            if not winusb.WinUsb_GetOverlappedResult(self.win, ctypes.byref(ov),
                                                     ctypes.byref(written), False):
                raise RuntimeError("USB %s overlapped result failed: %d" %
                                   ("write" if write else "read", ctypes.get_last_error()))
        return written.value

    def write(self, data: bytes):
        buf = ctypes.create_string_buffer(data, len(data))
        return self._io(True, EP_OUT, buf, len(data))

    def read(self, maxlen=4096):
        buf = ctypes.create_string_buffer(maxlen)
        got = self._io(False, EP_IN, buf, maxlen)
        return buf.raw[:got]


def build_packet(msg_type, seq, payload=b"", arg0=0, arg1=0):
    hdr = struct.pack("<IHHIIIIII", MAGIC, VERSION, msg_type, seq, len(payload),
                      arg0, arg1, zlib.crc32(payload) & 0xFFFFFFFF if payload else 0, 0)
    data = hdr + payload
    data += b"\x00" * ((4 - len(data) % 4) % 4)
    if len(data) % 512 == 0:
        data += b"\x00" * 4
    return data


def recv_packet(dev):
    raw = dev.read(4096)
    if len(raw) < 32:
        raise RuntimeError("short read %d bytes" % len(raw))
    magic, ver, typ, seq, length, arg0, arg1, crc, _res = struct.unpack("<IHHIIIIII", raw[:32])
    if magic != MAGIC:
        raise RuntimeError("bad magic 0x%08x" % magic)
    payload = raw[32:32 + length]
    if crc and (zlib.crc32(payload) & 0xFFFFFFFF) != crc:
        raise RuntimeError("payload crc mismatch")
    return typ, seq, arg0, arg1, payload


def request(dev, msg_type, payload=b"", arg0=0, arg1=0):
    global _seq
    _seq += 1
    dev.write(build_packet(msg_type, _seq, payload, arg0, arg1))
    typ, seq, a0, a1, pl = recv_packet(dev)
    if seq != _seq:
        print("warning: response seq %d != request %d" % (seq, _seq))
    return typ, a0, a1, pl


_seq = 0


def cmd_ping(dev):
    typ, a0, a1, pl = request(dev, MSG_PING)
    if typ != MSG_PONG or len(pl) < 32:
        print("unexpected response type=0x%04x len=%d" % (typ, len(pl)))
        return 1
    w, h, fw, mode, mode_mask, max_frame, caps = struct.unpack_from("<HHHBBII", pl, 0)
    print("PONG: %dx%d fw=0x%04x mode=%d mode_mask=0x%02x max_frame=%d caps=0x%x" %
          (w, h, fw, mode, mode_mask, max_frame, caps))
    return 0


def cmd_set_mode(dev, args):
    mode = int(args[0], 0) if len(args) > 0 else 0
    fps = int(args[1], 0) if len(args) > 1 else 10
    theme = int(args[2], 0) if len(args) > 2 else 0
    bright = int(args[3], 0) if len(args) > 3 else 50
    payload = struct.pack("<BBBBHH", mode, fps, theme, bright, 0, 0)
    typ, a0, a1, pl = request(dev, MSG_SET_MODE, payload)
    status = struct.unpack_from("<i", pl, 0)[0] if len(pl) >= 4 else None
    print("SET_MODE -> type=0x%04x status=%s extra=%d" % (typ, status, a1))
    return 0 if status == 0 else 1


def cmd_set_theme(dev, args):
    theme = int(args[0], 0) if len(args) > 0 else 0
    bg = int(args[1], 0) if len(args) > 1 else 0
    speed = int(args[2], 0) if len(args) > 2 else 50
    scale = int(args[3], 0) if len(args) > 3 else 100
    payload = struct.pack("<BBBBIIIIII", theme, bg, speed, scale,
                          0x101820, 0xFFFFFF, 0x00E5FF, 0x00B3FF, 0, 0)
    typ, a0, a1, pl = request(dev, MSG_SET_THEME, payload)
    status = struct.unpack_from("<i", pl, 0)[0] if len(pl) >= 4 else None
    print("SET_THEME -> type=0x%04x status=%s extra=%d" % (typ, status, a1))
    return 0 if status == 0 else 1


def cmd_metrics_demo(dev):
    # cpu 12.3%, mem 4096/16384 MB, gpu 45.6%, cpuT 48.5C, gpuT 55.0C
    payload = struct.pack("<HHHHhhhhIIII", 123, 4096, 16384, 456, 485, 550, 0, 0, 1234, 3600, 0, 0)
    typ, a0, a1, pl = request(dev, MSG_METRICS, payload)
    status = struct.unpack_from("<i", pl, 0)[0] if len(pl) >= 4 else None
    print("METRICS -> type=0x%04x status=%s count=%d" % (typ, status, a1))
    return 0 if status == 0 else 1


def cmd_raw(dev, args):
    t = int(args[0], 0) if args else MSG_PING
    a0 = int(args[1], 0) if len(args) > 1 else 0
    a1 = int(args[2], 0) if len(args) > 2 else 0
    typ, r0, r1, pl = request(dev, t, b"", a0, a1)
    print("raw: request type=0x%04x -> response type=0x%04x arg0=%d arg1=%d payload=%s" %
          (t, typ, r0, r1, pl.hex()))
    return 0


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    cmd = sys.argv[1].lower()
    args = sys.argv[2:]
    dev = Device()
    try:
        if cmd == "ping":
            return cmd_ping(dev)
        if cmd == "set-mode":
            return cmd_set_mode(dev, args)
        if cmd == "set-theme":
            return cmd_set_theme(dev, args)
        if cmd == "metrics-demo":
            return cmd_metrics_demo(dev)
        if cmd == "raw":
            return cmd_raw(dev, args)
        print(__doc__)
        return 2
    finally:
        dev.close()


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        print("ERROR:", exc, file=sys.stderr)
        sys.exit(1)
