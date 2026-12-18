#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
hid_read_reports.py — 直接从 Windows HID 层读取板子发出的原始 Input report。

用途：区分「固件没发 / USB 传输有问题」与「类驱动或 WinRT 没消费」。
对每个 VID_303A&MI_02 的 HID 集合接口：
  CreateFileW(overlapped) -> HidP_GetCaps 取 InputReportByteLength
  -> ReadFile 等待若干包，打印 ReportId 与首字节。

TLC 架构下每个传感器是独立集合（&COLxx），会枚举出多个路径。
只读 + 共享打开，不需要管理员权限。
"""
import ctypes
from ctypes import wintypes
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hid_diag import (open_target_device, hid, kernel32, GUID,
                      INVALID_HANDLE_VALUE, GENERIC_READ)

GENERIC_WRITE = 0x40000000
FILE_SHARE_READ = 1
FILE_SHARE_WRITE = 2
OPEN_EXISTING = 3
FILE_FLAG_OVERLAPPED = 0x40000000
ERROR_IO_PENDING = 997
WAIT_OBJECT_0 = 0
WAIT_TIMEOUT = 0x102
INFINITE = 0xFFFFFFFF


class OVERLAPPED(ctypes.Structure):
    _fields_ = [("Internal", ctypes.c_void_p),
                ("InternalHigh", ctypes.c_void_p),
                ("Offset", wintypes.DWORD),
                ("OffsetHigh", wintypes.DWORD),
                ("hEvent", wintypes.HANDLE)]


kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                                 ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD,
                                 ctypes.c_void_p]
kernel32.CreateFileW.restype = ctypes.c_void_p
kernel32.ReadFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD,
                              ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(OVERLAPPED)]
kernel32.ReadFile.restype = wintypes.BOOL
kernel32.WriteFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD,
                               ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(OVERLAPPED)]
kernel32.WriteFile.restype = wintypes.BOOL
kernel32.CreateEventW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL,
                                  wintypes.LPCWSTR]
kernel32.CreateEventW.restype = wintypes.HANDLE
kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
kernel32.WaitForSingleObject.restype = wintypes.DWORD
kernel32.GetOverlappedResult.argtypes = [ctypes.c_void_p, ctypes.POINTER(OVERLAPPED),
                                         ctypes.POINTER(wintypes.DWORD), wintypes.BOOL]
kernel32.GetOverlappedResult.restype = wintypes.BOOL
kernel32.CancelIoEx.argtypes = [ctypes.c_void_p, ctypes.POINTER(OVERLAPPED)]
kernel32.CloseHandle.argtypes = [ctypes.c_void_p]


def caps_input_len(fh):
    pp = ctypes.c_void_p()
    if not hid.HidD_GetPreparsedData(fh, ctypes.byref(pp)):
        return 0, None
    caps = ctypes.create_string_buffer(64)
    st = hid.HidP_GetCaps(pp, caps)
    n = ctypes.cast(ctypes.byref(caps, 4),
                    ctypes.POINTER(ctypes.c_ushort)).contents.value if st else 0
    return n, pp


def read_packets(fh, pkt_len, count=6, per_wait_ms=1500):
    out = []
    for _ in range(count):
        buf = ctypes.create_string_buffer(pkt_len)
        nread = wintypes.DWORD(0)
        ov = OVERLAPPED()
        ov.hEvent = kernel32.CreateEventW(None, True, False, None)
        ok = kernel32.ReadFile(fh, buf, pkt_len, ctypes.byref(nread), ctypes.byref(ov))
        gle = kernel32.GetLastError()
        if not ok and gle != ERROR_IO_PENDING:
            kernel32.CloseHandle(ov.hEvent)
            return out, "ReadFile failed GLE=%d" % gle
        if not ok:
            rc = kernel32.WaitForSingleObject(ov.hEvent, per_wait_ms)
            if rc == WAIT_TIMEOUT:
                kernel32.CancelIoEx(fh, ctypes.byref(ov))
                kernel32.CloseHandle(ov.hEvent)
                return out, "timeout waiting for Input report"
            if not kernel32.GetOverlappedResult(fh, ctypes.byref(ov),
                                                ctypes.byref(nread), True):
                kernel32.CloseHandle(ov.hEvent)
                return out, "GetOverlappedResult GLE=%d" % kernel32.GetLastError()
        kernel32.CloseHandle(ov.hEvent)
        data = buf.raw[:nread.value]
        out.append(data)
    return out, "ok"


def main():
    paths = open_target_device(
        lambda p: "VID_303A" in p.upper() and "MI_02" in p.upper())
    if not paths:
        print("NOT_FOUND: no HID interface for VID_303A&MI_02")
        return 1
    print("HID interface paths: %d" % len(paths))
    total_ok = 0
    for p in paths:
        print("\nPATH: %s" % p)
        fh = kernel32.CreateFileW(
            p, GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, None, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED, None)
        if fh in (None, INVALID_HANDLE_VALUE, 0):
            print("  CreateFileW FAILED GLE=%d (class driver may own it exclusively)"
                  % kernel32.GetLastError())
            continue
        pkt_len, pp = caps_input_len(fh)
        if pp:
            hid.HidD_FreePreparsedData(pp)
        if not pkt_len:
            print("  InputReportByteLength=0, skip")
            kernel32.CloseHandle(fh)
            continue
        print("  InputReportByteLength=%d" % pkt_len)
        packets, status = read_packets(fh, pkt_len)
        print("  read %d packets: %s" % (len(packets), status))
        for d in packets:
            print("    R%-2d len=%-3d %s" % (d[0] if d else -1, len(d),
                                             " ".join("%02X" % b for b in d[:16])))
        total_ok += len(packets)
        kernel32.CloseHandle(fh)
    print("\nTOTAL packets received: %d" % total_ok)
    return 0


if __name__ == "__main__":
    sys.exit(main())
