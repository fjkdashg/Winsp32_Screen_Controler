using System;
using System.Runtime.InteropServices;
using static SensorAutoRotate.Hardware.NativeMethods;

namespace SensorAutoRotate.Hardware
{
    /// <summary>显示器旋转（ChangeDisplaySettingsExW）。DMDO: 0/1/2/3 = 0/90/180/270。</summary>
    internal static class DisplayRotation
    {
        public static string Name(int dmdo)
        {
            switch (dmdo)
            {
                case 0: return "0°";
                case 1: return "90°";
                case 2: return "180°";
                case 3: return "270°";
                default: return "?" + dmdo;
            }
        }

        public static int GetOrientation()
        {
            var dm = new DEVMODE();
            dm.dmSize = (short)Marshal.SizeOf(typeof(DEVMODE));
            if (EnumDisplaySettingsW(null, ENUM_CURRENT_SETTINGS, ref dm))
                return dm.dmDisplayOrientation;
            return -1;
        }

        /// <summary>旋转主显示器。返回 0=成功。</summary>
        public static int Apply(int target)
        {
            var dm = new DEVMODE();
            dm.dmSize = (short)Marshal.SizeOf(typeof(DEVMODE));
            if (!EnumDisplaySettingsW(null, ENUM_CURRENT_SETTINGS, ref dm))
            {
                AppLogCompat.Log("apply_rotation: EnumDisplaySettings 失败");
                return -1;
            }
            int cur = dm.dmDisplayOrientation;
            if (cur == target) return 0;

            bool curPortrait = cur == 1 || cur == 3;
            bool tgtPortrait = target == 1 || target == 3;
            if (curPortrait != tgtPortrait)
            {
                int w = dm.dmPelsWidth, h = dm.dmPelsHeight;
                dm.dmPelsWidth = h; dm.dmPelsHeight = w;
            }
            dm.dmDisplayOrientation = target;
            dm.dmFields |= DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYORIENTATION;

            int r = ChangeDisplaySettingsExW(null, ref dm, IntPtr.Zero, 0, IntPtr.Zero);
            if (r != 0)
            {
                AppLogCompat.Log("apply_rotation: 动态应用失败 r=" + r + "，重试 CDS_UPDATEREGISTRY");
                r = ChangeDisplaySettingsExW(null, ref dm, IntPtr.Zero, CDS_UPDATEREGISTRY, IntPtr.Zero);
            }
            AppLogCompat.Log("apply_rotation: " + Name(cur) + " -> " + Name(target) + ", r=" + r);
            return r;
        }
    }

    /// <summary>避免 Config 与 Hardware 命名空间循环依赖的日志转发。</summary>
    internal static class AppLogCompat
    {
        public static void Log(string msg) => Config.AppLog.Write(msg);
    }
}
