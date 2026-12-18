using System;
using System.Diagnostics;
using System.IO;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;
using SensorAutoRotate.Cdc;
using SensorAutoRotate.Config;
using SensorAutoRotate.Hardware;
using SensorAutoRotate.Ui;

namespace SensorAutoRotate
{
    internal static class Program
    {
        private const string MUTEX_NAME = "SensorAutoRotateNetMutex";   // 与 Python 版不同，允许并存验证
        private const string RUN_KEY = @"Software\Microsoft\Windows\CurrentVersion\Run";
        private const string RUN_VALUE = "SensorAutoRotateNet";
        private static Mutex _mutex;
        private static bool _cliMode = false;   // 命令行模式：异常只写日志，不弹 MessageBox

        [STAThread]
        private static void Main(string[] args)
        {
            string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            AppLog.Init(Path.Combine(localAppData, "SensorAutoRotate"));
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);

            try
            {
                ParseAndRun(args);
            }
            catch (Exception ex)
            {
                AppLog.Write("主流程异常: " + ex);
                if (!_cliMode)
                    MessageBox.Show(ex.Message, "SensorAutoRotate 异常", MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
        }

        private static void ParseAndRun(string[] args)
        {
            bool once = false, removeAutorun = false, testPicker = false;
            string selftestOut = null, diagOut = null, flashPath = null, wifiScanOut = null;
            int? calibrate = null, setAngle = null;
            for (int i = 0; i < args.Length; i++)
            {
                switch (args[i].ToLowerInvariant())
                {
                    case "--selftest":
                        if (i + 1 < args.Length) selftestOut = args[++i];
                        break;
                    case "--diag":
                        if (i + 1 < args.Length) diagOut = args[++i];
                        break;
                    case "--once": once = true; break;
                    case "--test-picker": testPicker = true; break;
                    case "--remove-autorun": removeAutorun = true; break;
                    case "--flash":
                        if (i + 1 < args.Length) flashPath = args[++i];
                        break;
                    case "--wifi-scan":
                        if (i + 1 < args.Length) wifiScanOut = args[++i];
                        break;
                    case "--calibrate":
                        calibrate = (i + 1 < args.Length && int.TryParse(args[i + 1], out var cp)) ? cp : 0;
                        if (args[i + 1] == "90" || args[i + 1] == "0") i++;
                        break;
                    case "--set":
                        if (i + 1 < args.Length && int.TryParse(args[i + 1], out var sa)) { setAngle = sa; i++; }
                        break;
                }
            }

            if (selftestOut != null) { _cliMode = true; SelfTest.Run(selftestOut); return; }
            if (diagOut != null) { _cliMode = true; PoseDiag.Run(diagOut); return; }
            if (flashPath != null) { _cliMode = true; DoFlashCli(flashPath); return; }
            if (wifiScanOut != null) { _cliMode = true; DoWifiScanCli(wifiScanOut); return; }
            if (testPicker) { _cliMode = true; DoTestPicker(); return; }
            if (once) { DoOnce(); return; }
            if (setAngle.HasValue) { DoSet(setAngle.Value); return; }
            if (calibrate.HasValue) { DoCalibrate(calibrate.Value); return; }
            if (removeAutorun) { SetAutorun(false); return; }

            // 默认常驻（与 Python 版一致：启动不自动注册自启动）
            if (!SingleInstanceGate()) return;
            new TrayApp().Run();
        }

        // ---------- 各模式 ----------
        /// <summary>命令行设备侧 WiFi 扫描：--wifi-scan &lt;out文件&gt;，验证 SCAN 协议与解析。</summary>
        private static void DoWifiScanCli(string outPath)
        {
            var lines = new System.Collections.Generic.List<string>();
            try
            {
                lines.Add("开始设备侧 2.4G 扫描…");
                var r = WifiSync.Scan(null);   // CLI 模式无 SYS 上报，无需租约
                lines.Add("结果: " + r.msg);
                foreach (var ap in r.aps)
                    lines.Add(string.Format("AP ssid='{0}' rssi={1} ch={2}", ap.Ssid, ap.Rssi, ap.Channel));
            }
            catch (Exception ex) { lines.Add("异常: " + ex); }
            try { File.WriteAllLines(outPath, lines); } catch { }
        }

        /// <summary>
        /// 命令行 CDC 直刷：--flash &lt;bin路径&gt;。进度写 flash_cli_status.txt 供外部监控，
        /// 全程不弹框（_cliMode）。成功后等待设备重启上线并校验版本。
        /// </summary>
        private static void DoFlashCli(string path)
        {
            string statusPath = Path.Combine(AppLog.ConfigDir, "flash_cli_status.txt");
            Action<string> status = s =>
            {
                AppLog.Write("[flash-cli] " + s);
                try { File.WriteAllText(statusPath, s); } catch { }
            };
            try
            {
                if (!File.Exists(path)) { status("ERROR 文件不存在: " + path); return; }
                long size = new FileInfo(path).Length;
                string sha = FirmwareTransfer.Sha256File(path);
                status("START " + Path.GetFileName(path) + " " + size + "B " + sha);

                string port = CdcPortFinder.Find();
                if (string.IsNullOrEmpty(port)) { status("ERROR 未找到 CDC 设备(VID_303A/PID_1014)"); return; }
                status("PORT " + port);

                using (var cts = new System.Threading.CancellationTokenSource())
                using (var ser = CdcPort.Open(port, tries: 3))
                {
                    string deviceSha = FirmwareTransfer.Transfer(ser, path,
                        (d, t) => status("PROGRESS " + d + "/" + t),
                        s => status("STEP " + s),
                        cts.Token);
                    status("SHA_OK " + deviceSha);

                    string want = FirmwareTransfer.ParseVersion(Path.GetFileNameWithoutExtension(path));
                    var result = FirmwareTransfer.WaitReboot(want,
                        s => status("REBOOT " + s), cts.Token);
                    status((result.ok ? "DONE " : "FAIL ") + result.msg);
                }
            }
            catch (Exception ex)
            {
                status("ERROR " + ex.Message);
                AppLog.Write("[flash-cli] 异常: " + ex);
            }
        }

        private static void DoTestPicker()
        {
            // 隔离验证：单一 STA 线程里直接弹一次文件框，不涉及托盘/租约/其它线程。
            AppLog.Write("--test-picker: 即将弹文件框");
            using (var dlg = new OpenFileDialog
            {
                Title = "选择固件文件（测试）",
                Filter = "固件镜像 (*.bin)|*.bin|所有文件 (*.*)|*.*",
                CheckFileExists = true
            })
            {
                var r = dlg.ShowDialog();
                AppLog.Write("--test-picker: 返回 " + r + (r == DialogResult.OK ? " 文件=" + dlg.FileName : ""));
            }
        }

        private static void DoOnce()
        {
            var cfg = AppConfig.Load(Path.Combine(AppLog.ConfigDir, "config.json"));
            double[] g = new AccelerometerService().ReadG();
            if (g == null) { CopyableDialog.Info("加速度计读取失败（设备未连接？）"); return; }
            int? ang = PoseClassifier.Classify(g, cfg);
            string diag = "";
            if (cfg.HasG0 && cfg.HasG90)
            {
                var g0 = PoseClassifier.Unit(cfg.g0.ToArray());
                var g90 = PoseClassifier.Unit(cfg.g90.ToArray());
                double a = g[0] * g0[0] + g[1] * g0[1] + g[2] * g0[2];
                double b = g[0] * g90[0] + g[1] * g90[1] + g[2] * g90[2];
                diag = string.Format("\n投影 a(0°)={0:F2} b(90°)={1:F2}  θ={2:F1}°", a, b, Math.Atan2(b, a) * 180 / Math.PI);
            }
            string msg = string.Format(
                "重力向量  : X={0:+0.000;-0.000;0.000} Y={1:+0.000;-0.000;0.000} Z={2:+0.000;-0.000;0.000} (g){3}\n" +
                "判定角度  : {4}\n显示器状态: {5}\n标定配置  : {6}",
                g[0], g[1], g[2], diag,
                ang == null ? "保持现状" : DisplayRotation.Name(ang.Value),
                DisplayRotation.Name(DisplayRotation.GetOrientation()),
                cfg.HasG0 && cfg.HasG90 ? "双姿态已标定" : cfg.HasG0 ? "仅 0° 已标定（请补做 --calibrate 90）" : "未标定");
            AppLog.Write("--once -> " + (ang == null ? "hold" : DisplayRotation.Name(ang.Value)));
            CopyableDialog.Info(msg);
        }

        private static void DoCalibrate(int pose)
        {
            double[] g = new AccelerometerService().ReadG();
            string msg;
            if (g == null)
            {
                msg = "加速度计读取失败（设备未连接？）";
            }
            else
            {
                var cfg = AppConfig.Load(Path.Combine(AppLog.ConfigDir, "config.json"));
                if (pose == 0) cfg.g0 = new System.Collections.Generic.List<double> { Math.Round(g[0], 4), Math.Round(g[1], 4), Math.Round(g[2], 4) };
                else cfg.g90 = new System.Collections.Generic.List<double> { Math.Round(g[0], 4), Math.Round(g[1], 4), Math.Round(g[2], 4) };
                msg = string.Format("标定 {0}° 姿态完成：重力向量 ({1:F3}, {2:F3}, {3:F3})", pose, g[0], g[1], g[2]);
                if (pose == 90 && cfg.HasG0)
                {
                    var n = PoseClassifier.Cross(PoseClassifier.Unit(cfg.g0.ToArray()), PoseClassifier.Unit(g));
                    double nmag = Math.Sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    msg += "\n旋转轴模长 " + nmag.ToString("F2") + "（≈1.0 表示两姿态夹角接近 90°）";
                    if (nmag < 0.8) msg += "\n⚠️ 夹角偏离 90° 较多，建议重新标定两个姿态";
                }
                if (!cfg.HasG90 && pose == 0) msg += "\n下一步：顺时针转 90° 后执行 --calibrate 90";
                string path = Path.Combine(AppLog.ConfigDir, "config.json");
                cfg.Save(path);
                msg += "\n配置已保存到 " + path;
                AppLog.Write("--calibrate " + pose + ": g=[" + string.Join(",", g) + "]");
            }
            CopyableDialog.Info(msg);
        }

        private static void DoSet(int target)
        {
            int r = DisplayRotation.Apply(target);
            string msg = r == 0 ? "已旋转到 " + DisplayRotation.Name(target) : "旋转失败，错误码 " + r;
            AppLog.Write("--set: " + msg);
            CopyableDialog.Info(msg);
        }

        // ---------- 自启动 ----------
        private static string ExePath() => Application.ExecutablePath;

        private static void SetAutorun(bool enable)
        {
            try
            {
                using (var key = Registry.CurrentUser.OpenSubKey(RUN_KEY, true))
                {
                    if (key == null) return;
                    if (enable)
                    {
                        key.SetValue(RUN_VALUE, "\"" + ExePath() + "\"", RegistryValueKind.String);
                        AppLog.Write("set_autorun: 已注册 -> " + ExePath());
                    }
                    else if (key.GetValue(RUN_VALUE) != null)
                    {
                        key.DeleteValue(RUN_VALUE);
                        AppLog.Write("set_autorun: 已删除");
                    }
                }
            }
            catch (Exception ex) { AppLog.Write("set_autorun 失败: " + ex.Message); }
        }

        // ---------- 单实例 ----------
        private static bool SingleInstanceGate()
        {
            bool createdNew;
            _mutex = new Mutex(true, MUTEX_NAME, out createdNew);
            if (createdNew) return true;

            AppLog.Write("检测到已有实例在运行");
            bool takeover = MessageBox.Show(
                "检测到 SensorAutoRotate 已在运行。\n\n是否结束原有进程，并由本次启动接管？",
                "SensorAutoRotate 已在运行", MessageBoxButtons.YesNo, MessageBoxIcon.Question) == DialogResult.Yes;
            if (!takeover) { AppLog.Write("用户选择不接管，退出"); return false; }

            string img = Path.GetFileNameWithoutExtension(ExePath());
            foreach (var p in Process.GetProcessesByName(img))
            {
                if (p.Id == Process.GetCurrentProcess().Id) continue;
                try { p.Kill(); AppLog.Write("已结束旧进程 pid=" + p.Id); }
                catch (Exception ex) { AppLog.Write("结束旧进程失败: " + ex.Message); }
            }
            Thread.Sleep(1000);
            for (int i = 0; i < 6; i++)
            {
                try
                {
                    _mutex = new Mutex(true, MUTEX_NAME, out createdNew);
                    if (createdNew) { AppLog.Write("已接管"); return true; }
                }
                catch { }
                Thread.Sleep(500);
            }
            CopyableDialog.Info("旧进程结束失败，无法接管。请在任务管理器中手动结束后重试。");
            return false;
        }
    }
}
