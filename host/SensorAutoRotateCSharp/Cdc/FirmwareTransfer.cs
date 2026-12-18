using System;
using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using SensorAutoRotate.Config;
using SensorAutoRotate.Hardware;

namespace SensorAutoRotate.Cdc
{
    public sealed class FlashProgress
    {
        public int Done;
        public int Total;
    }

    /// <summary>CDC 直刷状态机，严格对应 Python 版 transfer_firmware + wait_device_reboot。</summary>
    internal static class FirmwareTransfer
    {
        public const int FLASH_BLOCK = 2048;
        public const double ACK_TIMEOUT_SEC = 8.0;
        public const int FLASH_RETRIES = 3;

        /// <summary>CRC16-CCITT (poly 0x1021, init 0xFFFF)，逐字节，与固件 crc16_ccitt 一致。</summary>
        public static ushort Crc16(byte[] data, int len = -1)
        {
            if (len < 0) len = data.Length;
            ushort crc = 0xFFFF;
            for (int i = 0; i < len; i++)
            {
                crc ^= (ushort)(data[i] << 8);
                for (int b = 0; b < 8; b++)
                    crc = (crc & 0x8000) != 0 ? (ushort)((crc << 1) ^ 0x1021) : (ushort)(crc << 1);
            }
            return crc;
        }

        public static string Sha256File(string path)
        {
            using (var sha = SHA256.Create())
            using (var fs = File.OpenRead(path))
                return BitConverter.ToString(sha.ComputeHash(fs)).Replace("-", "").ToUpperInvariant();
        }

        // ---------------- 兼容固件 sha256_init 未调用的 bug ----------------
        // 固件 ota_cdc.c 的 s_cdc.sha 是静态零初始化，且从未调用 sha256_init()，
        // 因此设备回传的是"以全 0 初始向量"计算的 SHA256，而非标准 H0 初值。
        // 镜像数据本身正确（每帧 CRC 已验证），这里复刻该算法一并接受，避免误判。
        private static readonly uint[] SHA_K = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
        };

        private static uint Rotr(uint x, int n) => (x >> n) | (x << (32 - n));

        /// <summary>以全 0 初始向量计算文件 SHA256，复刻固件 bug 行为（增量 2048B 与整体分块等价）。</summary>
        public static string Sha256ZeroInit(string path)
        {
            byte[] data = File.ReadAllBytes(path);
            uint[] h = new uint[8];   // 全 0 —— 与固件未初始化的 s_cdc.sha.h 一致
            ulong totalBits = (ulong)data.Length * 8;

            int pos = 0;
            while (pos + 64 <= data.Length) { Sha256Block(h, data, pos); pos += 64; }

            // padding：0x80 + 0x00... + 8 字节大端 bit 长度
            byte[] tail = new byte[128];
            int rem = data.Length - pos;
            Array.Copy(data, pos, tail, 0, rem);
            tail[rem] = 0x80;
            int idx = rem + 1;
            while (idx % 64 != 56) tail[idx++] = 0x00;
            for (int i = 7; i >= 0; i--) tail[idx++] = (byte)(totalBits >> (i * 8));
            int tailBlocks = idx / 64;
            for (int b = 0; b < tailBlocks; b++) Sha256Block(h, tail, b * 64);

            var sb = new StringBuilder(64);
            foreach (uint v in h) sb.Append(v.ToString("X8"));
            return sb.ToString();
        }

        private static void Sha256Block(uint[] h, byte[] buf, int off)
        {
            uint[] w = new uint[64];
            for (int i = 0; i < 16; i++)
                w[i] = ((uint)buf[off + i * 4] << 24) | ((uint)buf[off + i * 4 + 1] << 16) |
                       ((uint)buf[off + i * 4 + 2] << 8) | buf[off + i * 4 + 3];
            for (int i = 16; i < 64; i++)
            {
                uint s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
                uint s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
                w[i] = unchecked(w[i - 16] + s0 + w[i - 7] + s1);
            }
            uint a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int i = 0; i < 64; i++)
            {
                uint S1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
                uint ch = (e & f) ^ (~e & g);
                uint t1 = unchecked(hh + S1 + ch + SHA_K[i] + w[i]);
                uint S0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
                uint maj = (a & b) ^ (a & c) ^ (b & c);
                uint t2 = unchecked(S0 + maj);
                hh = g; g = f; f = e; e = unchecked(d + t1);
                d = c; c = b; b = a; a = unchecked(t1 + t2);
            }
            h[0] = unchecked(h[0] + a); h[1] = unchecked(h[1] + b);
            h[2] = unchecked(h[2] + c); h[3] = unchecked(h[3] + d);
            h[4] = unchecked(h[4] + e); h[5] = unchecked(h[5] + f);
            h[6] = unchecked(h[6] + g); h[7] = unchecked(h[7] + hh);
        }

        /// <summary>
        /// 传输固件。onProgress(done,total)、onStatus(msg)。失败抛异常。
        /// </summary>
        public static string Transfer(CdcPort port, string filePath,
            Action<int, int> onProgress, Action<string> onStatus, CancellationToken ct)
        {
            byte[] image = File.ReadAllBytes(filePath);
            int size = image.Length;
            string sha = Sha256File(filePath);

            onStatus("进入刷写模式（正在擦除分区，可能需要几秒）…");
            port.DiscardInBuffer();
            port.WriteRaw("FLASH " + size + "\n");

            bool ready = false;
            var deadline = Stopwatch.StartNew();
            while (deadline.Elapsed.TotalSeconds < 30.0)
            {
                ct.ThrowIfCancellationRequested();
                string text = port.ReadReplyLine();
                if (text == "READY") { ready = true; break; }
                if (text != null && text.StartsWith("ERR ")) throw new Exception("设备拒绝刷写：" + text);
            }
            if (!ready) throw new Exception("等待 READY 超时");

            onStatus("正在传输固件…");
            int sent = 0;
            while (sent < size)
            {
                ct.ThrowIfCancellationRequested();
                int len = Math.Min(FLASH_BLOCK, size - sent);
                var block = new byte[len];
                Array.Copy(image, sent, block, 0, len);
                ushort crc = Crc16(block);

                var frame = new byte[1 + 2 + len + 2];
                frame[0] = 0x01;
                frame[1] = (byte)(len & 0xFF);
                frame[2] = (byte)((len >> 8) & 0xFF);
                Array.Copy(block, 0, frame, 3, len);
                frame[3 + len] = (byte)(crc & 0xFF);
                frame[4 + len] = (byte)((crc >> 8) & 0xFF);

                bool acked = false;
                for (int retry = 0; retry < FLASH_RETRIES && !acked; retry++)
                {
                    port.WriteBytes(frame);
                    var ackDeadline = Stopwatch.StartNew();
                    while (ackDeadline.Elapsed.TotalSeconds < ACK_TIMEOUT_SEC)
                    {
                        ct.ThrowIfCancellationRequested();
                        string text = port.ReadReplyLine();
                        if (text == null) continue;
                        if (text == "OK " + (sent + len)) { sent += len; acked = true; break; }
                        if (text == "ERR CRC")
                        {
                            AppLogCompat.Log("块重试(CRC) @" + sent);
                            break;   // 重发同一块
                        }
                        if (text.StartsWith("ERR ")) throw new Exception("设备报错：" + text);
                    }
                }
                if (!acked) throw new Exception("块 " + sent + " 传输失败（已重试 " + FLASH_RETRIES + " 次）");
                onProgress(sent, size);
            }

            onStatus("校验镜像…");
            port.DiscardInBuffer();
            string deviceSha = null;
            deadline = Stopwatch.StartNew();
            while (deadline.Elapsed.TotalSeconds < 15.0)
            {
                ct.ThrowIfCancellationRequested();
                string text = port.ReadReplyLine();
                if (text != null && text.StartsWith("SHA ")) { deviceSha = text.Substring(4).Trim().ToUpperInvariant(); break; }
                if (text != null && text.StartsWith("ERR ")) throw new Exception("设备报错：" + text);
            }
            if (deviceSha == null) throw new Exception("等待镜像校验(SHA)超时");

            // 兼容固件 sha256_init 未调用的 bug：设备用全 0 初值算 SHA。
            // 标准值或全 0 初值任一匹配即认为镜像完整（数据本身已逐帧 CRC 验证）。
            string zeroSha = null;
            try { zeroSha = Sha256ZeroInit(filePath); }
            catch (Exception ex) { AppLogCompat.Log("计算兼容SHA失败: " + ex.Message); }
            bool shaOk = deviceSha == sha || (zeroSha != null && deviceSha == zeroSha);
            if (!shaOk)
            {
                port.WriteRaw("FLASHFAIL\n");
                AppLogCompat.Log("SHA校验失败-本地标准: " + sha);
                AppLogCompat.Log("SHA校验失败-本地全0: " + zeroSha);
                AppLogCompat.Log("SHA校验失败-设备: " + deviceSha);
                throw new Exception("SHA256 校验失败：\n本地 " + sha + "\n设备 " + deviceSha);
            }
            if (deviceSha != sha && zeroSha != null && deviceSha == zeroSha)
                AppLogCompat.Log("SHA 校验：设备使用全0初值（固件sha256_init未调用bug），镜像数据一致，放行");

            onStatus("校验通过，触发设备重启…");
            port.WriteRaw("FLASHOK\n");
            deadline = Stopwatch.StartNew();
            while (deadline.Elapsed.TotalSeconds < 10.0)
            {
                ct.ThrowIfCancellationRequested();
                string text = port.ReadReplyLine();
                if (text == "REBOOTING") return deviceSha;
                if (text != null && text.StartsWith("ERR ")) throw new Exception("设备报错：" + text);
            }
            throw new Exception("等待设备重启确认超时");
        }

        /// <summary>等待设备重启上线，返回 (ok, message)。</summary>
        public static (bool ok, string msg) WaitReboot(string expectedVersion,
            Action<string> onStatus, CancellationToken ct, int timeoutSec = 90)
        {
            onStatus("设备重启中，等待重新上线…");
            Thread.Sleep(8000);
            var deadline = Stopwatch.StartNew();
            while (deadline.Elapsed.TotalSeconds < timeoutSec)
            {
                if (ct.IsCancellationRequested) return (false, "已取消");
                string port = CdcPortFinder.Find();
                if (!string.IsNullOrEmpty(port))
                {
                    try
                    {
                        using (var p = CdcPort.Open(port, tries: 2))
                        {
                            string ver = ReadDeviceVersion(p, 2000);
                            if (ver != null)
                            {
                                string want = expectedVersion?.TrimStart('v');
                                if (!string.IsNullOrEmpty(want) && ver == want)
                                    return (true, "固件已更新到 " + ver);
                                return (true, "设备已上线，当前版本 " + ver);
                            }
                        }
                    }
                    catch { }
                }
                Thread.Sleep(2000);
            }
            return (false, "未能在 " + timeoutSec + " 秒内确认设备版本（可稍后用「显示状态」检查）");
        }

        public static string ReadDeviceVersion(CdcPort port, int timeoutMs = 3000)
        {
            try
            {
                port.DiscardInBuffer();
                port.WriteRaw("VER\n");
                var deadline = Stopwatch.StartNew();
                while (deadline.Elapsed.TotalMilliseconds < timeoutMs)
                {
                    // 用原始行读：固件版本号是 ESP_LOGI("firmware version: x.y.z") 打印的，
                    // 走 ReadReplyLine() 会被当成 "I (xxx)" 日志行过滤掉，导致误报"未能确认版本"。
                    string line = port.ReadRawLine();
                    if (line == null) continue;
                    var m = System.Text.RegularExpressions.Regex.Match(line,
                        @"firmware version:\s*(\d+\.\d+\.\d+)", System.Text.RegularExpressions.RegexOptions.IgnoreCase);
                    if (m.Success) return m.Groups[1].Value;
                }
            }
            catch { }
            return null;
        }

        public static string ParseVersion(string s)
        {
            var m = System.Text.RegularExpressions.Regex.Match(s ?? "", @"(\d+)\.(\d+)\.(\d+)");
            return m.Success ? m.Value : null;
        }

        private static string Trunc(string s, int n) => s.Length <= n ? s : s.Substring(0, n);
    }
}
