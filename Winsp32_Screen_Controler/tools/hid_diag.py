# -*- coding: utf-8 -*-
"""
hid_diag.py — 用 ctypes 复刻 Windows SensorsHid.dll 的 HID 解析流程，
定位「无法从 HID 集合描述符初始化传感器 (Code 10 / 0xC000000D)」的具体失败点。

步骤：
  1. SetupDi 枚举 HID 接口，找到 VID_303A&PID_1006&MI_02 的 HID 集合
  2. CreateFile 打开，HidD_GetPreparsedData 取 preparsed data
  3. HidP_GetCaps —— 集合 usage / 报告长度 / 链接集合节点数 / caps 计数
  4. HidP_GetLinkCollectionNodes —— 倒出集合树（这正是 SensorsHid.dll 用的）
  5. HidP_GetSpecificValueCaps —— 逐 usage 查 Input/Feature caps，
     打印 NTSTATUS：USAGE_NOT_FOUND 的那项就是驱动找不到的字段

只读操作，不需要管理员权限。
"""
import ctypes
from ctypes import wintypes
import sys

# ---------------- 常量 ----------------
DIGCF_PRESENT = 0x02
DIGCF_DEVICEINTERFACE = 0x10
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
GENERIC_READ = 0x80000000
FILE_SHARE_READ = 1
FILE_SHARE_WRITE = 2
OPEN_EXISTING = 3

HIDP_Input = 0
HIDP_Output = 1
HIDP_Feature = 2

STATUS_SUCCESS = 0x00110000  # HIDP_STATUS_SUCCESS

setupapi = ctypes.WinDLL("setupapi")
hid = ctypes.WinDLL("hid")
kernel32 = ctypes.WinDLL("kernel32")


class GUID(ctypes.Structure):
    _fields_ = [("Data1", wintypes.DWORD),
                ("Data2", wintypes.WORD),
                ("Data3", wintypes.WORD),
                ("Data4", ctypes.c_ubyte * 8)]


class SP_DEVICE_INTERFACE_DATA(ctypes.Structure):
    _fields_ = [("cbSize", wintypes.DWORD),
                ("InterfaceClassGuid", GUID),
                ("Flags", wintypes.DWORD),
                ("Reserved", ctypes.c_void_p)]


class HIDD_ATTRIBUTES(ctypes.Structure):
    _fields_ = [("Size", wintypes.DWORD),
                ("VendorID", ctypes.c_ushort),
                ("ProductID", ctypes.c_ushort),
                ("VersionNumber", ctypes.c_ushort)]


# ---------------- 函数原型 ----------------
hid.HidD_GetHidGuid.argtypes = [ctypes.POINTER(GUID)]
setupapi.SetupDiGetClassDevsW.argtypes = [ctypes.POINTER(GUID), wintypes.LPCWSTR,
                                          ctypes.c_void_p, wintypes.DWORD]
setupapi.SetupDiGetClassDevsW.restype = ctypes.c_void_p
setupapi.SetupDiEnumDeviceInterfaces.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                                 ctypes.POINTER(GUID), wintypes.DWORD,
                                                 ctypes.POINTER(SP_DEVICE_INTERFACE_DATA)]
setupapi.SetupDiGetDeviceInterfaceDetailW.argtypes = [ctypes.c_void_p,
                                                      ctypes.POINTER(SP_DEVICE_INTERFACE_DATA),
                                                      ctypes.c_void_p, wintypes.DWORD,
                                                      ctypes.POINTER(wintypes.DWORD),
                                                      ctypes.c_void_p]
setupapi.SetupDiDestroyDeviceInfoList.argtypes = [ctypes.c_void_p]
kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                                 ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD,
                                 ctypes.c_void_p]
kernel32.CreateFileW.restype = ctypes.c_void_p
hid.HidD_GetPreparsedData.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
hid.HidD_FreePreparsedData.argtypes = [ctypes.c_void_p]
hid.HidP_GetCaps.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
hid.HidP_GetCaps.restype = ctypes.c_long  # NTSTATUS
hid.HidP_GetLinkCollectionNodes.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                            ctypes.POINTER(wintypes.ULONG)]
hid.HidP_GetLinkCollectionNodes.restype = ctypes.c_long
hid.HidP_GetSpecificValueCaps.argtypes = [ctypes.c_void_p, ctypes.c_ushort,
                                          ctypes.c_ushort, ctypes.c_ushort,
                                          ctypes.c_ushort, ctypes.c_ushort,
                                          ctypes.c_void_p,
                                          ctypes.POINTER(wintypes.ULONG)]
hid.HidP_GetSpecificValueCaps.restype = ctypes.c_long


def open_target_device(path_filter):
    g = GUID()
    hid.HidD_GetHidGuid(ctypes.byref(g))
    hdev = setupapi.SetupDiGetClassDevsW(ctypes.byref(g), None, None,
                                         DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)
    if hdev in (None, INVALID_HANDLE_VALUE, 0):
        raise RuntimeError("SetupDiGetClassDevsW failed")
    idx = 0
    results = []
    while True:
        data = SP_DEVICE_INTERFACE_DATA()
        data.cbSize = ctypes.sizeof(SP_DEVICE_INTERFACE_DATA)
        if not setupapi.SetupDiEnumDeviceInterfaces(hdev, None, ctypes.byref(g), idx,
                                                    ctypes.byref(data)):
            break
        idx += 1
        needed = wintypes.DWORD(0)
        setupapi.SetupDiGetDeviceInterfaceDetailW(hdev, ctypes.byref(data), None, 0,
                                                  ctypes.byref(needed), None)
        if needed.value == 0:
            continue
        # SP_DEVICE_INTERFACE_DETAIL_DATA_W: DWORD cbSize; WCHAR DevicePath[1]
        class DETAIL(ctypes.Structure):
            _fields_ = [("cbSize", wintypes.DWORD),
                        ("DevicePath", ctypes.c_wchar * (needed.value // 2))]

        det = DETAIL()
        det.cbSize = 8
        if not setupapi.SetupDiGetDeviceInterfaceDetailW(hdev, ctypes.byref(data),
                                                         ctypes.byref(det), needed,
                                                         ctypes.byref(needed), None):
            continue
        path = det.DevicePath
        if path_filter(path):
            results.append(path)
    setupapi.SetupDiDestroyDeviceInfoList(hdev)
    return results


def main():
    # 目标：我们的板子（PID 1006 = v10；兼容旧 PID 以便对比）
    paths = open_target_device(lambda p: ("VID_303A" in p.upper() and "MI_02" in p.upper()))
    if not paths:
        print("NOT_FOUND: no HID collection for VID_303A&MI_02")
        return 1
    for p in paths:
        print("PATH:", p)
    path = paths[0]

    fh = kernel32.CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              None, OPEN_EXISTING, 0, None)
    if fh in (None, INVALID_HANDLE_VALUE, 0):
        print("ERROR: CreateFileW failed (GLE=%d)" % kernel32.GetLastError())
        return 1

    pp = ctypes.c_void_p()
    if not hid.HidD_GetPreparsedData(fh, ctypes.byref(pp)):
        print("ERROR: HidD_GetPreparsedData failed")
        return 1

    # ---- HidP_GetCaps ----
    caps = ctypes.create_string_buffer(64)  # HIDP_CAPS = 64 bytes
    st = hid.HidP_GetCaps(pp, caps)
    print("\n=== HidP_GetCaps: NTSTATUS=0x%08X ===" % (st & 0xFFFFFFFF))
    def u16(off):
        return ctypes.cast(ctypes.byref(caps, off), ctypes.POINTER(ctypes.c_ushort)).contents.value
    def u32(off):
        return ctypes.cast(ctypes.byref(caps, off), ctypes.POINTER(ctypes.c_ulong)).contents.value
    print("  UsagePage=0x%04X Usage=0x%04X" % (u16(2), u16(0)))
    print("  InputReportByteLength=%d OutputReportByteLength=%d FeatureReportByteLength=%d"
          % (u16(4), u16(6), u16(8)))
    print("  NumberLinkCollectionNodes=%d" % u16(44))
    print("  NumberInputButtonCaps=%d NumberInputValueCaps=%d NumberInputDataIndices=%d"
          % (u16(46), u16(48), u16(50)))
    print("  NumberFeatureButtonCaps=%d NumberFeatureValueCaps=%d NumberFeatureDataIndices=%d"
          % (u16(58), u16(60), u16(62)))
    print("  NumberOutputValueCaps=%d" % u16(54))

    # ---- HidP_GetLinkCollectionNodes ----
    n_nodes = u16(44)
    if n_nodes > 0:
        # HIDP_LINK_COLLECTION_NODE (x64): 6*USHORT + ULONG(bitfields) + pad + PVOID = 24
        NODE_SZ = 24
        nodes = ctypes.create_string_buffer(NODE_SZ * n_nodes)
        cnt = wintypes.ULONG(n_nodes)
        st = hid.HidP_GetLinkCollectionNodes(pp, nodes, ctypes.byref(cnt))
        print("\n=== HidP_GetLinkCollectionNodes: NTSTATUS=0x%08X nodes=%d ==="
              % (st & 0xFFFFFFFF, cnt.value))
        for i in range(cnt.value):
            base = i * NODE_SZ
            vals = []
            for k in range(6):
                vals.append(ctypes.cast(ctypes.byref(nodes, base + 2 * k),
                                        ctypes.POINTER(ctypes.c_ushort)).contents.value)
            link_usage, link_page, parent, n_children, next_sib, first_child = vals
            flags = ctypes.cast(ctypes.byref(nodes, base + 12),
                                ctypes.POINTER(ctypes.c_ulong)).contents.value
            ctype_ = flags & 0xFF
            print("  [%d] UsagePage=0x%04X Usage=0x%04X Type=%d Parent=%d Children=%d NextSib=%d FirstChild=%d"
                  % (i, link_page, link_usage, ctype_, parent, n_children, next_sib, first_child))

    # ---- HidP_GetSpecificValueCaps：复刻驱动按 usage 查找 ----
    CAPS_N = 64
    CAPS_BUF_SZ = 128  # 每元素按 128 字节预留（实际 sizeof(HIDP_VALUE_CAPS) 不会更大）
    probes = [
        ("INPUT   Sensor State          0x0201", HIDP_Input, 0x20, 0x0201),
        ("INPUT   Sensor Event          0x0202", HIDP_Input, 0x20, 0x0202),
        ("INPUT   Accel X               0x0453", HIDP_Input, 0x20, 0x0453),
        ("INPUT   Accel Y               0x0454", HIDP_Input, 0x20, 0x0454),
        ("INPUT   Accel Z               0x0455", HIDP_Input, 0x20, 0x0455),
        ("INPUT   Motion State          0x0451", HIDP_Input, 0x20, 0x0451),
        ("FEATURE Friendly Name        0x0301", HIDP_Feature, 0x20, 0x0301),
        ("FEATURE Persistent Unique ID 0x0302", HIDP_Feature, 0x20, 0x0302),
        ("FEATURE Sensor Status        0x0303", HIDP_Feature, 0x20, 0x0303),
        ("FEATURE Min Report Interval  0x0304", HIDP_Feature, 0x20, 0x0304),
        ("FEATURE Connection Type      0x0309", HIDP_Feature, 0x20, 0x0309),
        ("FEATURE Report Interval      0x030E", HIDP_Feature, 0x20, 0x030E),
        ("FEATURE Change Sensitivity   0x030F", HIDP_Feature, 0x20, 0x030F),
        ("FEATURE Accuracy             0x0312", HIDP_Feature, 0x20, 0x0312),
        ("FEATURE Resolution           0x0313", HIDP_Feature, 0x20, 0x0313),
        ("FEATURE Maximum              0x0314", HIDP_Feature, 0x20, 0x0314),
        ("FEATURE Minimum              0x0315", HIDP_Feature, 0x20, 0x0315),
        ("FEATURE Reporting State      0x0316", HIDP_Feature, 0x20, 0x0316),
        ("FEATURE Power State          0x0319", HIDP_Feature, 0x20, 0x0319),
    ]
    print("\n=== HidP_GetSpecificValueCaps（复刻驱动查找，0x00110000=成功） ===")
    for label, rt, page, usage in probes:
        buf = ctypes.create_string_buffer(CAPS_BUF_SZ * CAPS_N)
        cnt = wintypes.ULONG(CAPS_N)
        st = hid.HidP_GetSpecificValueCaps(pp, rt, page, usage, 0,
                                           buf, ctypes.byref(cnt))
        print("  %-38s -> NTSTATUS=0x%08X  caps=%d" % (label, st & 0xFFFFFFFF, cnt.value))

    hid.HidD_FreePreparsedData(pp)
    kernel32.CloseHandle(fh)
    return 0


if __name__ == "__main__":
    sys.exit(main())
