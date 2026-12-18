# -*- coding: utf-8 -*-
# 对每个 HID 集合路径: CreateFile(0 访问权) -> HidD_GetPreparsedData -> HidP_GetCaps 全量打印
import ctypes
from ctypes import wintypes
import sys, os

sys.path.insert(0, r"F:\WorkBuddy_Project\display-auto-rotate\Winsp32_Screen_Controler\tools")
from hid_diag import open_target_device, hid, kernel32, GUID

paths = open_target_device(lambda p: ("VID_303A" in p.upper() and "MI_02" in p.upper()))
print("paths:", len(paths))

# HIDP_CAPS x64 布局 (关键偏移)
# UsagePage(0) Usage(2) InputReportByteLength(4) OutputReportByteLength(6)
# FeatureReportByteLength(8) Reserved 12..32? -> 实际: USHORT 数组
# NumberLinkCollectionNodes(44) NumberInputButtonCaps(46) NumberInputValueCaps(48)
# NumberInputDataIndices(50) NumberOutputButtonCaps(52) NumberOutputValueCaps(54)
# NumberOutputDataIndices(56) NumberFeatureButtonCaps(58) NumberFeatureValueCaps(60)
# NumberFeatureDataIndices(62)

for i, p in enumerate(paths):
    print("\n===== [%d] %s" % (i, p[-60:]))
    # 0 访问权打开（只查询元数据，总能成功）
    fh = kernel32.CreateFileW(p, 0, 1 | 2, None, 3, 0, None)
    if fh in (None, 0) or fh == ctypes.c_void_p(-1).value:
        print("  CreateFileW(0) FAIL GLE=%d" % kernel32.GetLastError())
        continue
    pp = ctypes.c_void_p()
    if not hid.HidD_GetPreparsedData(fh, ctypes.byref(pp)):
        print("  GetPreparsedData FAIL GLE=%d" % kernel32.GetLastError())
        kernel32.CloseHandle(fh)
        continue
    caps = ctypes.create_string_buffer(64)
    st = hid.HidP_GetCaps(pp, caps)
    def u16(off):
        return ctypes.cast(ctypes.byref(caps, off), ctypes.POINTER(ctypes.c_ushort)).contents.value
    print("  GetCaps NTSTATUS=0x%08X" % (st & 0xFFFFFFFF))
    print("  UsagePage=0x%04X Usage=0x%04X" % (u16(2), u16(0)))
    print("  Input=%d Output=%d Feature=%d" % (u16(4), u16(6), u16(8)))
    print("  Nodes=%d InBtn=%d InVal=%d InIdx=%d FeatBtn=%d FeatVal=%d FeatIdx=%d"
          % (u16(44), u16(46), u16(48), u16(50), u16(58), u16(60), u16(62)))
    hid.HidD_FreePreparsedData(pp)
    kernel32.CloseHandle(fh)
