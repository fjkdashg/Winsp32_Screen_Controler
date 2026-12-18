# -*- coding: utf-8 -*-
# 对照实验: 枚举全部 HID 接口, 对每个尝试 GetPreparsedData + GetCaps
import ctypes
from ctypes import wintypes
import sys
sys.path.insert(0, r"F:\WorkBuddy_Project\display-auto-rotate\Winsp32_Screen_Controler\tools")
from hid_diag import open_target_device, hid, kernel32

paths = open_target_device(lambda p: True)
print("total HID interfaces:", len(paths))

for i, p in enumerate(paths):
    tag = "BOARD" if ("VID_303A" in p.upper() and "MI_02" in p.upper()) else "other"
    fh = kernel32.CreateFileW(p, 0, 1 | 2, None, 3, 0, None)
    if fh in (None, 0) or fh == ctypes.c_void_p(-1).value:
        print("[%d] %-5s open FAIL GLE=%d  %s" % (i, tag, kernel32.GetLastError(), p[-70:]))
        continue
    pp = ctypes.c_void_p()
    if not hid.HidD_GetPreparsedData(fh, ctypes.byref(pp)):
        print("[%d] %-5s preparsed FAIL GLE=%d  %s" % (i, tag, kernel32.GetLastError(), p[-70:]))
        kernel32.CloseHandle(fh)
        continue
    caps = ctypes.create_string_buffer(64)
    st = hid.HidP_GetCaps(pp, caps)
    def u16(off):
        return ctypes.cast(ctypes.byref(caps, off), ctypes.POINTER(ctypes.c_ushort)).contents.value
    print("[%d] %-5s st=0x%08X In=%d Out=%d Feat=%d UsagePage=0x%04X Usage=0x%04X  %s"
          % (i, tag, st & 0xFFFFFFFF, u16(4), u16(6), u16(8), u16(2), u16(0), p[-70:]))
    hid.HidD_FreePreparsedData(pp)
    kernel32.CloseHandle(fh)
