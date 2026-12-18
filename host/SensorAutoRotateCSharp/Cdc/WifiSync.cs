using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Text;
using System.Threading;
using SensorAutoRotate.Hardware;

namespace SensorAutoRotate.Cdc
{
    /// <summary>扫描到的一个 2.4G AP。</summary>
    internal sealed class WifiAp
    {
        public string Ssid;
        public int Rssi;      // dBm，越接近 0 信号越强
        public int Channel;   // 2.4G 主信道 1~13
    }

    /// <summary>WiFi 配置下发 + 设备侧 2.4G 扫描，对应固件 CDC 的 SCAN / WIFI 命令。</summary>
    internal static class WifiSync
    {
        /// <summary>
        /// 让固件扫描附近 2.4G AP 并通过 CDC 回传。
        /// 协议：发 SCAN\n，设备回 SCANBEGIN\n、若干 AP &lt;rssi&gt; &lt;chan&gt; &lt;ssid&gt;\n、APEND\n。
        /// 租约：持有时 SYS 上报会让出串口；用完必须释放。
        /// </summary>
        public static (bool ok, string msg, List<WifiAp> aps) Scan(SemaphoreSlim lease)
        {
            var aps = new List<WifiAp>();
            bool got = false;
            CdcPort ser = null;
            HidKeepAlive keepalive = null;
            try
            {
                if (lease != null && !lease.Wait(TimeSpan.FromSeconds(8)))
                    return (false, "串口正忙（PC 状态上报占用中），请稍后重试。", aps);
                got = lease != null;

                string port = CdcPortFinder.Find();
                if (string.IsNullOrEmpty(port))
                    return (false, "未找到固件 CDC 串口（VID_303A/PID_1014），请确认设备已连接。", aps);

                // 固件日志走 CDC，需要 DTR 保活才能持续写入；SYS 让出后由这里维持
                try { keepalive = HidKeepAlive.Start(); }
                catch (Exception ex) { AppLogCompat.Log("HID保活启动失败: " + ex.Message); }

                try
                {
                    ser = CdcPort.Open(port, tries: 3, readTimeoutMs: 400, writeTimeoutMs: 1000);
                }
                catch (Exception ex)
                {
                    string detail = ex.Message;
                    if (detail.Contains("拒绝访问") || detail.Contains("Unauthorized"))
                        return (false, "无法打开 " + port + "：端口被其他程序占用。请关闭 CDC 日志窗口/串口工具后重试。", aps);
                    return (false, "无法打开 " + port + "：" + detail, aps);
                }

                ser.DiscardInBuffer();
                ser.WriteRaw("SCAN\n");

                // 扫描阻塞 1~3s，期间设备可能仍打日志；只认 AP/APEND 行，其余跳过。
                var deadline = Stopwatch.StartNew();
                bool sawBegin = false, ended = false;
                while (deadline.Elapsed.TotalSeconds < 12.0)
                {
                    string line = ser.ReadRawLine();
                    if (line == null) continue;
                    string t = line.Trim();
                    if (t == "SCANBEGIN") { sawBegin = true; continue; }
                    if (t == "APEND") { ended = true; break; }
                    if (t.StartsWith("AP ", StringComparison.Ordinal))
                    {
                        // 格式：AP <rssi> <chan> <ssid> —— ssid 可能含空格，故最多拆 4 段
                        string[] parts = t.Split(new[] { ' ' }, 4);
                        if (parts.Length == 4 &&
                            int.TryParse(parts[1], out int rssi) &&
                            int.TryParse(parts[2], out int chan) &&
                            !string.IsNullOrEmpty(parts[3]))
                        {
                            // 同一 SSID 可能出现多个 BSSID，只保留信号最强的一条
                            string ssid = parts[3].Trim();
                            int idx = aps.FindIndex(a => a.Ssid == ssid);
                            if (idx >= 0)
                            {
                                if (rssi > aps[idx].Rssi) { aps[idx].Rssi = rssi; aps[idx].Channel = chan; }
                            }
                            else
                            {
                                aps.Add(new WifiAp { Ssid = ssid, Rssi = rssi, Channel = chan });
                            }
                        }
                    }
                }

                if (!sawBegin && !ended && aps.Count == 0)
                    return (false, "设备未响应 SCAN 命令——请确认固件版本 ≥ 17.6.49（含 SCAN 支持）。", aps);
                if (aps.Count == 0)
                    return (true, "扫描完成，但附近没有可发现的 2.4G 网络。", aps);
                return (true, "设备扫描到 " + aps.Count + " 个 2.4G 网络。", aps);
            }
            catch (Exception ex)
            {
                AppLogCompat.Log("WiFi扫描失败: " + ex.Message);
                return (false, "扫描失败：" + ex.Message, aps);
            }
            finally
            {
                ser?.Dispose();
                keepalive?.Dispose();
                if (got) lease.Release();
            }
        }

        /// <summary>返回 (ok, 用户可见消息)，不回显密码。</summary>
        public static (bool ok, string msg) Send(string ssid, string password, SemaphoreSlim lease)
        {
            ssid = (ssid ?? "").Trim();
            password = password ?? "";
            if (ssid.Length == 0 || ssid.Contains(" ")) return (false, "SSID 不能为空，也不能包含空格。");
            if (password.Length == 0) return (false, "请输入 Wi-Fi 密码。");

            bool got = false;
            try
            {
                if (lease != null && !lease.Wait(TimeSpan.FromSeconds(8)))
                    return (false, "串口正忙（PC 状态上报占用中），请稍后重试。");
                got = lease != null;
            }
            catch (Exception ex)
            {
                return (false, "获取串口失败：" + ex.Message);
            }

            string port = CdcPortFinder.Find();
            if (string.IsNullOrEmpty(port))
            {
                if (got) lease.Release();
                return (false, "未找到固件 CDC 串口（VID_303A/PID_1014），请确认设备已连接。");
            }

            HidKeepAlive keepalive = null;
            try { keepalive = HidKeepAlive.Start(); }
            catch (Exception ex) { AppLogCompat.Log("HID保活启动失败: " + ex.Message); }

            CdcPort ser = null;
            try
            {
                try
                {
                    ser = CdcPort.Open(port, tries: 3, readTimeoutMs: 100, writeTimeoutMs: 1000);
                }
                catch (Exception ex)
                {
                    string detail = ex.Message;
                    if (detail.Contains("拒绝访问") || detail.Contains("Unauthorized"))
                        return (false, "无法打开 " + port + "：端口正被其他程序占用。请关闭 CDC 日志窗口/其他串口工具后重试。");
                    return (false, "无法打开 " + port + "：" + detail);
                }

                bool confirmed = false;
                ser.DiscardInBuffer();
                ser.WriteRaw("WIFI " + ssid + " " + password + "\n");
                var deadline = Stopwatch.StartNew();
                while (deadline.Elapsed.TotalSeconds < 3.0)
                {
                    string line = ser.ReadRawLine();
                    if (line == null) continue;
                    AppLogCompat.Log("wifi sync: " + line);
                    if (line.ToLowerInvariant().Contains("credentials saved")) { confirmed = true; break; }
                }

                if (confirmed)
                    return (true, "WiFi 已同步到设备（SSID=" + ssid + "，端口=" + port + "）。\n密码已写入设备 NVS，未在日志中显示。");
                return (true, "已向设备发送 WiFi 配置（SSID=" + ssid + "，端口=" + port + "）。\n请在设备 -1 页 NETWORK INFO 确认连接状态。");
            }
            catch (Exception ex)
            {
                AppLogCompat.Log("WiFi同步失败: " + ex.Message);
                return (false, "下发失败：" + ex.Message);
            }
            finally
            {
                keepalive?.Dispose();
                ser?.Dispose();
                if (got) lease.Release();
            }
        }
    }
}
