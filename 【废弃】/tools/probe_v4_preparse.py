# -*- coding: utf-8 -*-
# 探针: 对 VID_303A&PID_1014&MI_02 的每个 HID 集合取 preparsed caps + Feature 按钮数组的
#       usage 映射, 复现驱动 HidP_GetUsages 路径, 定位 0xC011000F (NO_DATA) 根因。
import ctypes
from ctypes import wintypes
import sys, os

sys.path.insert(0, r"F:\WorkBuddy_Project\display-auto-rotate\Winsp32_Screen_Controler\tools")
from hid_diag import open_target_device, hid, kernel32, GUID, INVALID_HANDLE_VALUE

HIDP_Feature = 2

hid.HidP_GetButtonCaps.argtypes = [ctypes.c_ushort, ctypes.c_void_p,
                                   ctypes.POINTER(wintypes.USHORT),
                                   ctypes.c_void_p]
hid.HidP_GetButtonCaps.restype = ctypes.c_long
hid.HidP_GetUsages.argtypes = [ctypes.c_ushort, ctypes.c_ushort,
                               ctypes.POINTER(wintypes.USHORT),
                               ctypes.POINTER(wintypes.ULONG),
                               ctypes.c_void_p,
                               ctypes.c_void_p, wintypes.ULONG]
hid.HidP_GetUsages.restype = ctypes.c_long

STATUS_NAMES = {
    0x00110000: "SUCCESS",
    0xC0110002: "USAGE_NOT_FOUND",
    0xC0110003: "VALUE_OUT_OF_RANGE",
    0xC0110004: "BAD_LOGICAL_VALUES",
    0xC0110005: "VALUE_NOT_ARRAY",
    0xC0110006: "USAGE_NOT_ARRAY",
    0xC0110007: "BUFFER_TOO_SMALL",
    0xC011000D: "INVALID_REPORT_TYPE",
    0xC011000E: "INVALID_REPORT_LENGTH",
    0xC011000F: "NO_DATA",
}

def stname(st):
    v = st & 0xFFFFFFFF
    return "0x%08X %s" % (v, STATUS_NAMES.get(v, "?"))

def u16(buf, off):
    return ctypes.cast(ctypes.byref(buf, off), ctypes.POINTER(ctypes.c_ushort)).contents.value

paths = open_target_device(lambda p: ("VID_303A" in p.upper() and "PID_1014" in p.upper()
                                      and "MI_02" in p.upper()))
print("collections found:", len(paths))

BTN_CAPS_SZ = 96  # HIDP_BUTTON_CAPS x64

for ci, p in enumerate(paths):
    tag = p.split("Col")[-1].split("#")[0] if "Col" in p else "?"
    print("\n===== Col%s  %s" % (tag, p[-40:]))
    fh = kernel32.CreateFileW(p, 0, 1 | 2, None, 3, 0, None)
    if fh in (None, INVALID_HANDLE_VALUE, 0):
        print("  CreateFileW FAIL GLE=%d" % kernel32.GetLastError())
        continue
    pp = ctypes.c_void_p()
    if not hid.HidD_GetPreparsedData(fh, ctypes.byref(pp)):
        print("  GetPreparsedData FAIL GLE=%d" % kernel32.GetLastError())
        kernel32.CloseHandle(fh)
        continue
    caps = ctypes.create_string_buffer(64)
    st = hid.HidP_GetCaps(pp, caps)
    print("  GetCaps %s  UsagePage=0x%04X Usage=0x%04X" % (stname(st), u16(caps, 2), u16(caps, 0)))
    print("  In=%d Out=%d Feat=%d  FeatBtnCaps=%d FeatValCaps=%d FeatDataIdx=%d"
          % (u16(caps, 4), u16(caps, 6), u16(caps, 8),
             u16(caps, 58), u16(caps, 60), u16(caps, 62)))

    nbtn = u16(caps, 58)
    if nbtn > 0:
        buf = ctypes.create_string_buffer(BTN_CAPS_SZ * nbtn)
        cnt = wintypes.USHORT(nbtn)
        st = hid.HidP_GetButtonCaps(HIDP_Feature, buf, ctypes.byref(cnt), pp)
        print("  HidP_GetButtonCaps(Feature) %s count=%d" % (stname(st), cnt.value))
        for k in range(cnt.value):
            base = k * BTN_CAPS_SZ
            usage_page = u16(buf, base + 0)
            report_id = buf[base + 2]
            bitfield = u16(buf, base + 4)
            link = u16(buf, base + 6)
            umin = u16(buf, base + 8)
            umax = u16(buf, base + 10)
            is_range = buf[base + 50]
            print("    [%d] Page=0x%04X RID=%d BitField=0x%04X Link=%d UsageMin=0x%04X UsageMax=0x%04X IsRange=%d"
                  % (k, usage_page, report_id, bitfield, link, umin, umax, is_range))

            # 复现驱动: 构造 12B feature 报告(带 RID), 全 0 payload -> 看初始 NO_DATA?
            # 这里先只做 usage 查询能力测试: 用全零报告和合法报告各测一次
            for fill_name, fill in (("zero", 0x00), ("sel-packed", 0x29)):
                rpt = ctypes.create_string_buffer(12)
                rpt[0] = report_id
                for j in range(1, 11):
                    rpt[j] = fill
                ulist = (wintypes.USHORT * 8)()
                ulen = wintypes.ULONG(8)
                st2 = hid.HidP_GetUsages(usage_page, link,
                                         ctypes.byref(ulist), ctypes.byref(ulen), pp,
                                         rpt, 12)
                got = ["0x%04X" % ulist[j] for j in range(min(ulen.value, 8))]
                print("      GetUsages(%s payload) %s usages=%s"
                      % (fill_name, stname(st2), got))
    else:
        print("  (no feature button caps)")

    hid.HidD_FreePreparsedData(pp)
    kernel32.CloseHandle(fh)
