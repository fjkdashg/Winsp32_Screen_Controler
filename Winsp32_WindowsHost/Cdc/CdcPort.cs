using System;
using System.IO.Ports;
using System.Management;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using SensorAutoRotate.Hardware;

namespace SensorAutoRotate.Cdc
{
    /// <summary>按 VID_303A + PID_1014 找 ESP32 复合设备里的 CDC 串口（对应 list_ports）。</summary>
    internal static class CdcPortFinder
    {
        public static string Find()
        {
            try
            {
                using (var searcher = new ManagementObjectSearcher(
                    "SELECT DeviceID, PNPDeviceID FROM Win32_PnPEntity WHERE Name LIKE '%(COM%'"))
                {
                    foreach (var obj in searcher.Get())
                    {
                        string pnp = obj["PNPDeviceID"] as string ?? "";
                        string dev = obj["DeviceID"] as string ?? "";
                        string hwid = (pnp + " " + dev).ToUpperInvariant();
                        if (hwid.Contains("303A") && hwid.Contains("1014"))
                        {
                            var m = Regex.Match(pnp + " " + dev, @"COM\d+");
                            if (m.Success) return m.Value;
                        }
                    }
                }
            }
            catch { }
            // 回退：遍历串口名 + 注册表设备参数
            try
            {
                using (var searcher = new ManagementObjectSearcher("SELECT * FROM Win32_SerialPort"))
                {
                    foreach (var obj in searcher.Get())
                    {
                        string pnp = obj["PNPDeviceID"] as string ?? "";
                        string id = obj["DeviceID"] as string ?? "";
                        string hwid = (pnp + " " + id).ToUpperInvariant();
                        if (hwid.Contains("303A") && hwid.Contains("1014") && !string.IsNullOrEmpty(id))
                            return id;
                    }
                }
            }
            catch { }
            return null;
        }
    }

    /// <summary>串口包装：打开/读行/写，DTR=True，可过滤 ESP-IDF 日志行。</summary>
    internal sealed class CdcPort : IDisposable
    {
        private SerialPort _ser;
        public string PortName { get; private set; }

        public static CdcPort Open(string port, int tries = 3, int delayMs = 800, int readTimeoutMs = 500, int writeTimeoutMs = 3000)
        {
            Exception last = null;
            for (int i = 0; i < tries; i++)
            {
                var ser = new SerialPort(port, 115200)
                {
                    ReadTimeout = readTimeoutMs,
                    WriteTimeout = writeTimeoutMs,
                    Encoding = Encoding.UTF8   // 中文 SSID 走 UTF-8，默认 ASCII 会解码成 ?
                };
                try
                {
                    ser.Open();
                    ser.DtrEnable = true;
                    Thread.Sleep(300);
                    ser.DiscardInBuffer();
                    return new CdcPort { _ser = ser, PortName = port };
                }
                catch (Exception ex)
                {
                    last = ex;
                    // 打开失败的实例必须 Dispose，否则半开的 COM 句柄会残留，
                    // 下一次 Open 继续撞 Access denied，甚至触发 USB-CDC 原生层崩溃。
                    try { ser.Dispose(); } catch { }
                    bool denied = ex is UnauthorizedAccessException ||
                                  ex.Message.IndexOf("denied", StringComparison.OrdinalIgnoreCase) >= 0;
                    AppLogCompat.Log("打开 " + port + " 失败(第" + (i + 1) + "次, " +
                        ex.GetType().Name + (denied ? ", 端口占用" : "") + "): " + ex.Message);
                    // 端口被占用多半是另一线程正在关闭，给更长的释放窗口。
                    if (i < tries - 1) Thread.Sleep(denied ? Math.Max(delayMs, 1200) : delayMs);
                }
            }
            throw new IOException("无法打开 " + port + "：" + last?.GetType().Name + ": " + last?.Message);
        }

        public void WriteLine(string line)
        {
            var bytes = Encoding.UTF8.GetBytes(line + "\n");
            _ser.Write(bytes, 0, bytes.Length);
            _ser.BaseStream.Flush();
        }

        public void WriteBytes(byte[] bytes)
        {
            _ser.Write(bytes, 0, bytes.Length);
            _ser.BaseStream.Flush();
        }

        public void WriteRaw(string text)
        {
            var bytes = Encoding.UTF8.GetBytes(text);   // 中文 SSID/密码需 UTF-8，否则下发乱码
            _ser.Write(bytes, 0, bytes.Length);
            _ser.BaseStream.Flush();
        }

        public void DiscardInBuffer() { try { _ser.DiscardInBuffer(); } catch { } }

        /// <summary>读一行（跳过空行与 ESP-IDF I/W/E 日志行）；返回文本或 null。</summary>
        public string ReadReplyLine()
        {
            try
            {
                string line = _ser.ReadLine();
                if (string.IsNullOrEmpty(line)) return null;
                string text = line.TrimEnd('\r', '\n');
                // 刷机诊断：设备关键日志（image received / cdc flash / ERR）即使被过滤也要记录
                if (Regex.IsMatch(text, @"^[IWE]\s*\(\d+\)"))
                {
                    if (text.Contains("image received") || text.Contains("cdc flash") ||
                        text.Contains("ota_cdc") || text.Contains("ERR "))
                        AppLogCompat.Log("[设备] " + text);
                    return null;
                }
                return text;
            }
            catch (TimeoutException) { return null; }
        }

        public string ReadRawLine()
        {
            try { return _ser.ReadLine()?.TrimEnd('\r', '\n'); }
            catch (TimeoutException) { return null; }
        }

        public void Dispose()
        {
            if (_ser == null) return;
            try { if (_ser.IsOpen) _ser.Close(); } catch { }
            try { _ser.Dispose(); } catch { }
            _ser = null;
        }
    }
}
