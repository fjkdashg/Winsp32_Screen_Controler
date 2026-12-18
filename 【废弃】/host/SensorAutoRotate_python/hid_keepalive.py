# -*- coding: utf-8 -*-
"""ESP32-S3 TinyUSB CDC OUT 端点保活。

板子在 USB 枚举后如果没有持续的 HID Feature Get 轮询，CDC 的 OUT 端点会停止，
表现为 Windows 串口工具打开 COMx 成功但 write() 超时。这里用 ctypes 直接调用
Windows HID API，每 100ms 发一次 HidD_GetFeature，避免依赖 hidapi DLL。
"""
import ctypes
import threading
from ctypes import wintypes

DIGCF_PRESENT = 0x02
DIGCF_DEVICEINTERFACE = 0x10
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
FILE_SHARE_READ = 1
FILE_SHARE_WRITE = 2
OPEN_EXISTING = 3

setupapi = ctypes.WinDLL("setupapi")
hid = ctypes.WinDLL("hid")
kernel32 = ctypes.WinDLL("kernel32")


class GUID(ctypes.Structure):
    _fields_ = [("Data1", wintypes.DWORD), ("Data2", wintypes.WORD),
                ("Data3", wintypes.WORD), ("Data4", ctypes.c_ubyte * 8)]


class SP_DEVICE_INTERFACE_DATA(ctypes.Structure):
    _fields_ = [("cbSize", wintypes.DWORD), ("InterfaceClassGuid", GUID),
                ("Flags", wintypes.DWORD), ("Reserved", ctypes.c_void_p)]


class HIDP_CAPS(ctypes.Structure):
    _fields_ = [("UsagePage", ctypes.c_ushort), ("Usage", ctypes.c_ushort),
                ("InputReportByteLength", ctypes.c_ushort),
                ("OutputReportByteLength", ctypes.c_ushort),
                ("FeatureReportByteLength", ctypes.c_ushort),
                ("Reserved", ctypes.c_ushort * 4),
                ("NumberOfLinkCollectionNodes", ctypes.c_ushort),
                ("NumberOfInputButtonCaps", ctypes.c_ushort),
                ("NumberOfInputValueCaps", ctypes.c_ushort),
                ("NumberOfInputDataIndices", ctypes.c_ushort),
                ("NumberOfOutputButtonCaps", ctypes.c_ushort),
                ("NumberOfOutputValueCaps", ctypes.c_ushort),
                ("NumberOfOutputDataIndices", ctypes.c_ushort),
                ("NumberOfFeatureButtonCaps", ctypes.c_ushort),
                ("NumberOfFeatureValueCaps", ctypes.c_ushort),
                ("NumberOfFeatureDataIndices", ctypes.c_ushort)]


hid.HidD_GetHidGuid.argtypes = [ctypes.POINTER(GUID)]
hid.HidD_GetPreparsedData.argtypes = [wintypes.HANDLE, ctypes.POINTER(ctypes.c_void_p)]
hid.HidD_GetPreparsedData.restype = wintypes.BOOL
hid.HidD_FreePreparsedData.argtypes = [ctypes.c_void_p]
hid.HidP_GetCaps.argtypes = [ctypes.c_void_p, ctypes.POINTER(HIDP_CAPS)]
hid.HidP_GetCaps.restype = ctypes.c_long
setupapi.SetupDiGetClassDevsW.argtypes = [ctypes.POINTER(GUID), wintypes.LPCWSTR,
                                          ctypes.c_void_p, wintypes.DWORD]
setupapi.SetupDiGetClassDevsW.restype = ctypes.c_void_p
setupapi.SetupDiEnumDeviceInterfaces.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                                  ctypes.POINTER(GUID), wintypes.DWORD,
                                                  ctypes.POINTER(SP_DEVICE_INTERFACE_DATA)]
setupapi.SetupDiGetDeviceInterfaceDetailW.argtypes = [
    ctypes.c_void_p, ctypes.POINTER(SP_DEVICE_INTERFACE_DATA), ctypes.c_void_p,
    wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
setupapi.SetupDiDestroyDeviceInfoList.argtypes = [ctypes.c_void_p]
kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                                 ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD,
                                 ctypes.c_void_p]
kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
hid.HidD_GetFeature.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.ULONG]
hid.HidD_GetFeature.restype = wintypes.BOOL


def _hid_paths():
    guid = GUID()
    hid.HidD_GetHidGuid(ctypes.byref(guid))
    hdev = setupapi.SetupDiGetClassDevsW(ctypes.byref(guid), None, None,
                                         DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)
    if not hdev or hdev == INVALID_HANDLE_VALUE:
        return []

    paths = []
    idx = 0
    while True:
        data = SP_DEVICE_INTERFACE_DATA()
        data.cbSize = ctypes.sizeof(SP_DEVICE_INTERFACE_DATA)
        if not setupapi.SetupDiEnumDeviceInterfaces(hdev, None, ctypes.byref(guid),
                                                    idx, ctypes.byref(data)):
            break
        idx += 1
        needed = wintypes.DWORD(0)
        setupapi.SetupDiGetDeviceInterfaceDetailW(hdev, ctypes.byref(data), None, 0,
                                                  ctypes.byref(needed), None)
        if needed.value == 0:
            continue

        class DETAIL(ctypes.Structure):
            _fields_ = [("cbSize", wintypes.DWORD),
                        ("DevicePath", ctypes.c_wchar * (needed.value // 2))]

        detail = DETAIL()
        detail.cbSize = 8
        if not setupapi.SetupDiGetDeviceInterfaceDetailW(
                hdev, ctypes.byref(data), ctypes.byref(detail), needed,
                ctypes.byref(needed), None):
            continue
        path = detail.DevicePath
        upper = path.upper()
        if "VID_303A" in upper and "PID_1014" in upper:
            # MI_02 是复合设备里的 HID 集合，CDC OUT 保活必须走它；优先尝试
            if "MI_02" in upper:
                paths.insert(0, path)
            else:
                paths.append(path)
    setupapi.SetupDiDestroyDeviceInfoList(hdev)
    return paths


def start(log=None):
    """启动 HID Feature 保活，返回 stop()；失败时返回 None"""
    def _log(msg):
        if log:
            log(msg)

    paths = _hid_paths()
    _log("HID 候选接口数: %d" % len(paths))
    for path in paths:
        tag = "MI_02" if "MI_02" in path.upper() else "OTHER"
        handle = kernel32.CreateFileW(
            path, GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, None, OPEN_EXISTING, 0, None)
        if not handle or handle == INVALID_HANDLE_VALUE:
            _log("HID %s CreateFile 失败 GLE=%d" % (tag, ctypes.get_last_error()))
            continue

        pp = ctypes.c_void_p()
        if not hid.HidD_GetPreparsedData(handle, ctypes.byref(pp)):
            _log("HID %s GetPreparsedData 失败 GLE=%d" % (tag, ctypes.get_last_error()))
            kernel32.CloseHandle(handle)
            continue
        caps = HIDP_CAPS()
        status = hid.HidP_GetCaps(pp, ctypes.byref(caps))
        hid.HidD_FreePreparsedData(pp)
        report_len = caps.FeatureReportByteLength
        if status != 0x00110000 or report_len < 2:
            _log("HID %s GetCaps status=0x%08X featLen=%d" % (tag, status & 0xFFFFFFFF, report_len))
            kernel32.CloseHandle(handle)
            continue

        # HID Feature 报告第 0 字节是 Report ID，板子从 1 开始编号
        buf = (ctypes.c_ubyte * report_len)()
        buf[0] = 1
        stop_event = threading.Event()

        def worker():
            while not stop_event.wait(0.1):
                hid.HidD_GetFeature(handle, buf, report_len)

        thread = threading.Thread(target=worker, daemon=True)
        thread.start()
        _log("HID %s 保活已启动, featLen=%d" % (tag, report_len))

        def stop():
            stop_event.set()
            thread.join(timeout=1)
            kernel32.CloseHandle(handle)

        return stop

    _log("未找到可打开的 HID Feature 接口，CDC OUT 可能无法写入")
    return None
