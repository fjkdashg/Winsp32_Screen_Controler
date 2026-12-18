using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Linq;
using System.Net.NetworkInformation;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace SensorAutoRotate.Hardware
{
    /// <summary>
    /// Windows 本机硬件占用采集，合成 SYS 帧：
    ///   SYS cpu,mem,gpu,vram,rx,tx,disk,dr,dw
    /// 数据源与 Python 版 pc_stats_client.py 完全一致：PDH + 网络计数器 + 注册表显存容量。
    /// </summary>
    internal sealed class SystemMetrics : IDisposable
    {
        // ---------- PDH 原生声明 ----------
        private const int PDH_FMT_DOUBLE = 0x00000200;
        private const int PDH_MORE_DATA = unchecked((int)0x80000702);

        [StructLayout(LayoutKind.Sequential)]
        private struct PDH_FMT_COUNTERVALUE { public uint CStatus; public double doubleValue; }

        [StructLayout(LayoutKind.Sequential)]
        private struct PDH_FMT_COUNTERVALUE_ITEM_W
        {
            public IntPtr szName;
            public PDH_FMT_COUNTERVALUE FmtValue;
        }

        [DllImport("pdh.dll", CharSet = CharSet.Unicode)] private static extern int PdhOpenQueryW(string source, uint userData, out IntPtr query);
        [DllImport("pdh.dll", CharSet = CharSet.Unicode)] private static extern int PdhAddEnglishCounterW(IntPtr query, string path, uint userData, out IntPtr counter);
        [DllImport("pdh.dll")] private static extern int PdhCollectQueryData(IntPtr query);
        [DllImport("pdh.dll")] private static extern int PdhGetFormattedCounterValue(IntPtr counter, int format, IntPtr type, out PDH_FMT_COUNTERVALUE value);
        [DllImport("pdh.dll", CharSet = CharSet.Unicode)] private static extern int PdhGetFormattedCounterArrayW(IntPtr counter, int format, ref uint bufferSize, ref uint itemCount, IntPtr buffer);
        [DllImport("pdh.dll")] private static extern int PdhCloseQuery(IntPtr query);

        private const string PATH_CPU = @"\Processor(_Total)\% Processor Time";
        private const string PATH_GPU_ENG = @"\GPU Engine(*)\Utilization Percentage";
        private const string PATH_GPU_MEM = @"\GPU Adapter Memory(*)\Dedicated Usage";
        private const string PATH_DISK_R = @"\PhysicalDisk(*)\Disk Read Bytes/sec";
        private const string PATH_DISK_W = @"\PhysicalDisk(*)\Disk Write Bytes/sec";

        private readonly Dictionary<string, IntPtr> _handles = new Dictionary<string, IntPtr>();
        private IntPtr _query = IntPtr.Zero;
        private string _pdhError;

        private long _vramTotal;
        private readonly Dictionary<string, (ulong tx, ulong rx)> _prevNet = new Dictionary<string, (ulong, ulong)>();
        private string _activeNic;
        private readonly PerformanceCounter _cpuFallback;

        public string PdhError => _pdhError;
        public long VramTotal => _vramTotal;

        public SystemMetrics()
        {
            try
            {
                int st = PdhOpenQueryW(null, 0, out _query);
                if (st != 0) throw new Exception("PdhOpenQueryW failed: " + st);
                AddCounter("cpu", PATH_CPU);
                AddCounter("gpu_eng", PATH_GPU_ENG);
                AddCounter("gpu_mem", PATH_GPU_MEM);
                AddCounter("disk_r", PATH_DISK_R);
                AddCounter("disk_w", PATH_DISK_W);
                PdhCollectQueryData(_query);   // 预热
            }
            catch (Exception ex)
            {
                _pdhError = ex.Message;
                try { _cpuFallback = new PerformanceCounter("Processor", "% Processor Time", "_Total"); _cpuFallback.NextValue(); }
                catch { }
            }

            _vramTotal = VramTotalBytes();
            // 网络计数器基线
            foreach (var nic in NetworkInterface.GetAllNetworkInterfaces())
            {
                var s = SafeIpStats(nic);
                if (s != null) _prevNet[nic.Name] = (s.Value.sent, s.Value.recv);
            }
        }

        private void AddCounter(string key, string path)
        {
            IntPtr h;
            int st = PdhAddEnglishCounterW(_query, path, 0, out h);
            _handles[key] = st == 0 ? h : IntPtr.Zero;   // 单个失败不影响其他项
        }

        private double Scalar(string key)
        {
            if (!_handles.TryGetValue(key, out var h) || h == IntPtr.Zero) return 0.0;
            PDH_FMT_COUNTERVALUE v;
            int st = PdhGetFormattedCounterValue(h, PDH_FMT_DOUBLE, IntPtr.Zero, out v);
            return (st == 0 && v.CStatus == 0) ? v.doubleValue : 0.0;
        }

        private Dictionary<string, double> Array(string key)
        {
            var result = new Dictionary<string, double>();
            if (!_handles.TryGetValue(key, out var h) || h == IntPtr.Zero) return result;

            uint size = 0, count = 0;
            PdhGetFormattedCounterArrayW(h, PDH_FMT_DOUBLE, ref size, ref count, IntPtr.Zero);
            if (size == 0 || count == 0) return result;

            int itemSize = Marshal.SizeOf(typeof(PDH_FMT_COUNTERVALUE_ITEM_W));
            IntPtr buf = IntPtr.Zero;
            try
            {
                for (int attempt = 0; attempt < 8; attempt++)
                {
                    if (buf != IntPtr.Zero) Marshal.FreeHGlobal(buf);
                    buf = Marshal.AllocHGlobal((int)size);
                    int st = PdhGetFormattedCounterArrayW(h, PDH_FMT_DOUBLE, ref size, ref count, buf);
                    if (st != PDH_MORE_DATA) break;
                }
                for (uint i = 0; i < count; i++)
                {
                    var item = (PDH_FMT_COUNTERVALUE_ITEM_W)Marshal.PtrToStructure(
                        new IntPtr(buf.ToInt64() + i * itemSize), typeof(PDH_FMT_COUNTERVALUE_ITEM_W));
                    if (item.FmtValue.CStatus != 0 || item.szName == IntPtr.Zero) continue;
                    string name = Marshal.PtrToStringUni(item.szName);
                    if (!string.IsNullOrEmpty(name)) result[name] = item.FmtValue.doubleValue;
                }
            }
            catch { }
            finally { if (buf != IntPtr.Zero) Marshal.FreeHGlobal(buf); }
            return result;
        }

        private static (ulong sent, ulong recv)? SafeIpStats(NetworkInterface nic)
        {
            try
            {
                var v4 = nic.GetIPv4Statistics();
                ulong sent = (ulong)Math.Max(0, v4.BytesSent), recv = (ulong)Math.Max(0, v4.BytesReceived);
                return (sent, recv);
            }
            catch { return null; }
        }

        /// <summary>采样一帧并格式化为 SYS 行。</summary>
        public string SampleLine()
        {
            double cpu = 0, gpu = 0, dedicated = 0;
            string diskName = "";
            double diskR = 0, diskW = 0;

            if (_query != IntPtr.Zero)
            {
                PdhCollectQueryData(_query);
                cpu = Scalar("cpu");
                if (_handles["cpu"] == IntPtr.Zero && _cpuFallback != null)
                {
                    try { cpu = _cpuFallback.NextValue(); } catch { }
                }
                foreach (var v in Array("gpu_eng").Values) if (v > gpu) gpu = v;
                dedicated = Array("gpu_mem").Values.Sum();

                var reads = Array("disk_r");
                var writes = Array("disk_w");
                const double mb = 1024.0 * 1024.0;
                double bestSum = 0;
                foreach (var kv in reads)
                {
                    if (kv.Key.ToLowerInvariant() == "_total") continue;
                    double r = Math.Max(0, kv.Value) / mb;
                    double w = writes.TryGetValue(kv.Key, out var wv) ? Math.Max(0, wv) / mb : 0;
                    if (r + w > bestSum) { bestSum = r + w; diskName = kv.Key; diskR = r; diskW = w; }
                }
            }
            else
            {
                cpu = 0;
                try { cpu = _cpuFallback?.NextValue() ?? 0; } catch { }
            }

            double mem = MemoryPercent();
            double vram = _vramTotal > 0 ? dedicated * 100.0 / _vramTotal : 0.0;
            var (tx, rx) = NetworkRates();

            return string.Format(CultureInfo.InvariantCulture, "SYS {0},{1},{2},{3},{4},{5},{6},{7},{8}\n",
                Clamp(cpu, 0, 100), Clamp(mem, 0, 100), Clamp(gpu, 0, 100), Clamp(vram, 0, 100),
                Clamp(rx, 0, 9999), Clamp(tx, 0, 9999), DiskLabel(diskName),
                Clamp(diskR, 0, 9999), Clamp(diskW, 0, 9999));
        }

        private (double tx, double rx) NetworkRates()
        {
            var cur = new Dictionary<string, (ulong tx, ulong rx)>();
            var rates = new Dictionary<string, (double tx, double rx)>();
            foreach (var nic in NetworkInterface.GetAllNetworkInterfaces())
            {
                string low = nic.Name.ToLowerInvariant();
                if (low.StartsWith("lo") || low.Contains("loopback") || low.StartsWith("isatap")) continue;
                var s = SafeIpStats(nic);
                if (s == null) continue;
                cur[nic.Name] = (s.Value.sent, s.Value.recv);
                if (!_prevNet.TryGetValue(nic.Name, out var prev)) { rates[nic.Name] = (0, 0); continue; }
                double tx = (double)s.Value.sent - prev.tx, rx = (double)s.Value.recv - prev.rx;
                if (tx < 0 || rx < 0) { tx = rx = 0; }   // 计数器复位
                const double scale = 1024.0 * 1024.0;
                rates[nic.Name] = (tx / scale, rx / scale);
            }
            _prevNet.Clear();
            foreach (var kv in cur) _prevNet[kv.Key] = kv.Value;

            string bestName = null;
            (double tx, double rx) best = (0, 0);
            foreach (var kv in rates)
                if (kv.Value.tx + kv.Value.rx > best.tx + best.rx) { bestName = kv.Key; best = kv.Value; }

            if (_activeNic != null && rates.TryGetValue(_activeNic, out var active))
            {
                if (active.tx + active.rx > 0.01 && active.tx + active.rx >= (best.tx + best.rx) * 0.6)
                    return active;   // 迟滞：当前网卡还有流量就保持
            }
            _activeNic = bestName;
            return best;
        }

        // ---------- 辅助 ----------
        private static int Clamp(double value, int low, int high)
        {
            int n;
            try { n = (int)Math.Round(value, MidpointRounding.AwayFromZero); }
            catch { n = low; }
            if (double.IsNaN(value)) n = low;
            return Math.Max(low, Math.Min(high, n));
        }

        private static double MemoryPercent()
        {
            try
            {
                var m = new MEMORYSTATUSEX();
                m.Length = (uint)Marshal.SizeOf(typeof(MEMORYSTATUSEX));
                if (GlobalMemoryStatusEx(ref m))
                    return 100.0 * (m.TotalPhys - m.AvailPhys) / m.TotalPhys;
            }
            catch { }
            return 0;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct MEMORYSTATUSEX
        {
            public uint Length; public uint MemoryLoad;
            public ulong TotalPhys, AvailPhys, TotalPageFile, AvailPageFile, TotalVirtual, AvailVirtual, AvailExtendedVirtual;
        }
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool GlobalMemoryStatusEx(ref MEMORYSTATUSEX m);

        private static long VramTotalBytes()
        {
            long total = 0;
            try
            {
                using (var root = Registry.LocalMachine.OpenSubKey(
                    @"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}"))
                {
                    if (root == null) return 0;
                    foreach (var sub in root.GetSubKeyNames())
                    {
                        try
                        {
                            using (var k = root.OpenSubKey(sub))
                            {
                                var v = k?.GetValue("HardwareInformation.qwMemorySize");
                                if (v is long l && l > 0) total += l;
                                else if (v is ulong u && u > 0) total += (long)u;
                                else if (v is int i && i > 0) total += i;
                            }
                        }
                        catch { }
                    }
                }
            }
            catch { }
            return total;
        }

        private static readonly Regex DriveLetter = new Regex(@"\b([A-Za-z]):", RegexOptions.Compiled);
        private static readonly Regex DriveNumber = new Regex(@"(PhysicalDrive\d+|Disk\s*\d+)", RegexOptions.Compiled | RegexOptions.IgnoreCase);

        /// <summary>PDH 实例名压成固件可接受的短标签（只允许 A-Za-z0-9:_-.）。</summary>
        private static string DiskLabel(string instance)
        {
            instance = instance ?? "";
            var m = DriveLetter.Match(instance);
            if (m.Success) return m.Groups[1].Value.ToUpperInvariant();
            m = DriveNumber.Match(instance);
            if (m.Success) return Regex.Replace(m.Value, @"\s+", "");
            string label = Regex.Replace(instance, @"[^A-Za-z0-9_:.\-]", "");
            if (label.Length > 15) label = label.Substring(0, 15);
            return label.Length > 0 ? label : "Disk";
        }

        public void Dispose()
        {
            if (_query != IntPtr.Zero)
            {
                try { PdhCloseQuery(_query); } catch { }
                _query = IntPtr.Zero;
            }
            _cpuFallback?.Dispose();
        }
    }
}
