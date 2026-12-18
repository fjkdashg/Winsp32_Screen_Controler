using System;
using System.IO;
using System.Text;
using SensorAutoRotate.Cdc;
using SensorAutoRotate.Config;
using SensorAutoRotate.Hardware;

namespace SensorAutoRotate
{
    /// <summary>无窗口自检：验证 CRC16 / 姿态判定 / SYS 帧格式，结果写入文件。</summary>
    internal static class SelfTest
    {
        public static void Run(string outPath)
        {
            var sb = new StringBuilder();
            int pass = 0, fail = 0;

            void Check(string name, bool ok, string detail)
            {
                sb.AppendLine((ok ? "[PASS] " : "[FAIL] ") + name + "  " + detail);
                if (ok) pass++; else fail++;
            }

            // ---------- CRC16（金标准来自 Python _crc16_ccitt） ----------
            var crcResult = CheckCRC();
            sb.Append(crcResult.log);
            pass += crcResult.passed;
            fail += crcResult.failed;

            // ---------- 姿态判定 ----------
            var cfg = new AppConfig
            {
                g0 = new System.Collections.Generic.List<double> { 1, 0, 0 },
                g90 = new System.Collections.Generic.List<double> { 0, 1, 0 },
                angle_offset = 0
            };
            int? c0 = PoseClassifier.Classify(new[] { 1.0, 0, 0 }, cfg);
            Check("姿态判定 0°", c0 == 0, "得到=" + c0);
            int? c90 = PoseClassifier.Classify(new[] { 0, 1.0, 0 }, cfg);
            Check("姿态判定 90°", c90 == 1, "得到=" + c90);
            int? c180 = PoseClassifier.Classify(new[] { -1.0, 0, 0 }, cfg);
            Check("姿态判定 180°", c180 == 2, "得到=" + c180);
            int? c270 = PoseClassifier.Classify(new[] { 0, -1.0, 0 }, cfg);
            Check("姿态判定 270°", c270 == 3, "得到=" + c270);
            int? cFlat = PoseClassifier.Classify(new[] { 0, 0, 1.0 }, cfg);
            Check("姿态判定 平放保持", cFlat == null, "得到=" + cFlat);
            int? cEdge = PoseClassifier.Classify(new[] { Math.Cos(40 * Math.PI / 180), Math.Sin(40 * Math.PI / 180), 0 }, cfg);
            Check("姿态判定 边界40°保持", cEdge == null, "得到=" + cEdge);

            // ---------- SYS 帧格式 ----------
            try
            {
                using (var m = new SystemMetrics())
                {
                    string line = m.SampleLine();
                    string[] parts = line.Trim().Split(',');
                    bool prefix = line.StartsWith("SYS ");
                    bool nine = parts.Length == 9;
                    bool nums = true;
                    if (nine)
                    {
                        for (int i = 0; i < 9; i++)
                        {
                            string f = parts[i];
                            if (i == 6) continue; // disk 名称
                            if (i == 0) f = f.Substring(4); // 去 "SYS "
                            if (!int.TryParse(f, out _)) { nums = false; break; }
                        }
                    }
                    Check("SYS 帧行", prefix && nine && nums, "[" + line.Trim() + "]");
                }
            }
            catch (Exception ex)
            {
                Check("SYS 帧行", false, "异常: " + ex.Message);
            }

            // ---------- CDC 端口发现 ----------
            try
            {
                string port = CdcPortFinder.Find();
                Check("CDC 端口发现", !string.IsNullOrEmpty(port), "找到=" + (port ?? "无"));
            }
            catch (Exception ex)
            {
                Check("CDC 端口发现", false, "异常: " + ex.Message);
            }

            // ---------- 全0初值 SHA256（金标准来自 Python 复刻固件算法） ----------
            try
            {
                var shaCases = new (byte[] data, string exp, string name)[]
                {
                    (new byte[0], "361AB6322FA9E7A7BB23818D839E01BDDAFDF47305426EDD297AEDB9F6202BAE", "SHA0 空"),
                    (Encoding.ASCII.GetBytes("abc"), "47503433482E4DF44ACE424FF2C6BF2097C825ADA75403E1BDB11D8EAEC6CE4E", "SHA0 abc"),
                    (Encoding.ASCII.GetBytes("123456789"), "0A935765A39EFB274F13C32C5E5ECA53046507342DD38C68CA3AE5A2040FD544", "SHA0 123456789"),
                    (Bytes(1000, _ => (byte)'A'), "48D6E0FF613D089C390F80F9D8B4E268B27699B6A8C24E98A771F25DD47D2AEE", "SHA0 A*1000"),
                    (Bytes(256, i => (byte)i), "8C3E6B140F8C15D6FE996D637E237C8E926AA02718A9F9B998D4C57DAE9462BE", "SHA0 0..255")
                };
                string tmp = Path.Combine(Path.GetTempPath(), "sar_sha0_test.bin");
                foreach (var c in shaCases)
                {
                    File.WriteAllBytes(tmp, c.data);
                    string got = FirmwareTransfer.Sha256ZeroInit(tmp);
                    Check(c.name, got == c.exp, "期望=" + c.exp.Substring(0, 16) + "… 得到=" + got.Substring(0, 16) + "…");
                }
                try { File.Delete(tmp); } catch { }
            }
            catch (Exception ex)
            {
                Check("SHA0 组", false, "异常: " + ex.Message);
            }

            sb.AppendLine();
            sb.AppendLine("总计: PASS=" + pass + "  FAIL=" + fail);
            try { File.WriteAllText(outPath, sb.ToString(), Encoding.UTF8); } catch { }
        }

        private static (string log, int passed, int failed) CheckCRC()
        {
            var log = new StringBuilder();
            int pass = 0, fail = 0;
            // (数据, 期望值, 名称) —— 期望值来自 Python
            var cases = new (byte[] data, ushort exp, string name)[]
            {
                (new byte[0], 0xFFFF, "CRC 空"),
                (Encoding.ASCII.GetBytes("123456789"), 0x29B1, "CRC 123456789"),
                (Bytes(16, i => (byte)i), 0x3B37, "CRC 0..15"),
                (Repeat(new byte[]{0x01,0x00,0x08}, 10), 0x20CE, "CRC 帧头x10"),
                (Bytes(2048, i => 0xFF), 0x33D7, "CRC 0xFF x2048"),
                (Encoding.ASCII.GetBytes("FLASH test data 12345"), 0x76C4, "CRC FLASH行")
            };
            foreach (var c in cases)
            {
                ushort got = FirmwareTransfer.Crc16(c.data);
                bool ok = got == c.exp;
                log.AppendLine((ok ? "[PASS] " : "[FAIL] ") + c.name +
                    "  期望=0x" + c.exp.ToString("X4") + " 得到=0x" + got.ToString("X4"));
                if (ok) pass++; else fail++;
            }
            return (log.ToString(), pass, fail);
        }

        private static byte[] Bytes(int n, Func<int, byte> f)
        {
            var b = new byte[n];
            for (int i = 0; i < n; i++) b[i] = f(i);
            return b;
        }
        private static byte[] Repeat(byte[] pattern, int times)
        {
            var b = new byte[pattern.Length * times];
            for (int i = 0; i < b.Length; i++) b[i] = pattern[i % pattern.Length];
            return b;
        }
    }
}
