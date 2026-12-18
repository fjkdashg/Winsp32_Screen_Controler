using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using static SensorAutoRotate.Hardware.NativeMethods;

namespace SensorAutoRotate.Hardware
{
    /// <summary>
    /// ESP32-S3 TinyUSB CDC OUT 端点保活：每 100ms 发一次 HidD_GetFeature。
    /// 逻辑逐行对应 hid_keepalive.py。
    /// </summary>
    internal sealed class HidKeepAlive : IDisposable
    {
        private IntPtr _handle = IntPtr.Zero;
        private Thread _thread;
        private volatile bool _stop;
        private byte[] _buf;
        private uint _reportLen;

        public static HidKeepAlive Start()
        {
            var paths = HidPaths();
            AppLogCompat.Log("HID 候选接口数: " + paths.Count);
            foreach (var path in paths)
            {
                string tag = path.ToUpperInvariant().Contains("MI_02") ? "MI_02" : "OTHER";
                IntPtr h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, IntPtr.Zero, OPEN_EXISTING, 0, IntPtr.Zero);
                if (h == IntPtr.Zero || h == INVALID_HANDLE_VALUE)
                {
                    AppLogCompat.Log("HID " + tag + " CreateFile 失败 GLE=" + Marshal.GetLastWin32Error());
                    continue;
                }

                IntPtr pp;
                if (!HidD_GetPreparsedData(h, out pp))
                {
                    AppLogCompat.Log("HID " + tag + " GetPreparsedData 失败 GLE=" + Marshal.GetLastWin32Error());
                    CloseHandle(h);
                    continue;
                }
                HIDP_CAPS caps;
                int status = HidP_GetCaps(pp, out caps);
                HidD_FreePreparsedData(pp);
                ushort reportLen = caps.FeatureReportByteLength;
                if (status != 0x00110000 || reportLen < 2)
                {
                    AppLogCompat.Log("HID " + tag + " GetCaps status=0x" + status.ToString("X8") + " featLen=" + reportLen);
                    CloseHandle(h);
                    continue;
                }

                var buf = new byte[reportLen];
                buf[0] = 1;   // Report ID，板子从 1 开始
                var keep = new HidKeepAlive
                {
                    _handle = h,
                    _buf = buf,
                    _reportLen = reportLen
                };
                keep._thread = new Thread(keep.Worker) { IsBackground = true };
                keep._thread.Start();
                AppLogCompat.Log("HID " + tag + " 保活已启动, featLen=" + reportLen);
                return keep;
            }
            AppLogCompat.Log("未找到可打开的 HID Feature 接口，CDC OUT 可能无法写入");
            return null;
        }

        private void Worker()
        {
            while (!_stop)
            {
                try { HidD_GetFeature(_handle, _buf, _reportLen); }
                catch { }
                Thread.Sleep(100);
            }
        }

        private static List<string> HidPaths()
        {
            var result = new List<string>();
            GUID guid;
            HidD_GetHidGuid(out guid);
            IntPtr hdev = SetupDiGetClassDevsW(ref guid, null, IntPtr.Zero, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
            if (hdev == IntPtr.Zero || hdev == INVALID_HANDLE_VALUE) return result;

            try
            {
                uint idx = 0;
                while (true)
                {
                    var data = new SP_DEVICE_INTERFACE_DATA();
                    data.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVICE_INTERFACE_DATA));
                    if (!SetupDiEnumDeviceInterfaces(hdev, IntPtr.Zero, ref guid, idx++, ref data)) break;

                    uint needed = 0;
                    SetupDiGetDeviceInterfaceDetailW(hdev, ref data, IntPtr.Zero, 0, out needed, IntPtr.Zero);
                    if (needed == 0) continue;

                    IntPtr detail = Marshal.AllocHGlobal((int)needed);
                    try
                    {
                        // cbSize 字段值：64位=8, 32位=6（Windows 要求的完整结构大小）
                        Marshal.WriteInt32(detail, 0, IntPtr.Size == 8 ? 8 : 6);
                        uint size = needed;
                        if (!SetupDiGetDeviceInterfaceDetailW(hdev, ref data, detail, size, out needed, IntPtr.Zero))
                            continue;
                        // SP_DEVICE_INTERFACE_DETAIL_DATA_W: cbSize 是 DWORD(4字节)，
                        // DevicePath 从偏移 4 开始（与 ctypes 自动对齐一致）。
                        // 误用 8 会吃掉 "\\?\" 前缀导致 CreateFile GLE=123。
                        const int offset = 4;
                        string path = Marshal.PtrToStringUni(new IntPtr(detail.ToInt64() + offset));
                        if (string.IsNullOrEmpty(path)) continue;
                        string upper = path.ToUpperInvariant();
                        if (upper.Contains("VID_303A") && upper.Contains("PID_1014"))
                        {
                            AppLogCompat.Log("HID 路径: " + Sub(path, 90));
                            if (upper.Contains("MI_02")) result.Insert(0, path);
                            else result.Add(path);
                        }
                    }
                    finally { Marshal.FreeHGlobal(detail); }
                }
            }
            finally { SetupDiDestroyDeviceInfoList(hdev); }
            return result;
        }

        private static string Sub(string s, int n) => s.Length <= n ? s : s.Substring(0, n);

        public void Dispose()
        {
            _stop = true;
            try { _thread?.Join(1000); } catch { }
            if (_handle != IntPtr.Zero && _handle != INVALID_HANDLE_VALUE)
            {
                try { CloseHandle(_handle); } catch { }
                _handle = IntPtr.Zero;
            }
        }
    }
}
