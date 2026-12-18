using System;
using System.Drawing;
using System.IO;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;
using SensorAutoRotate.Cdc;
using SensorAutoRotate.Config;
using SensorAutoRotate.Hardware;
using SensorAutoRotate.Ui;

namespace SensorAutoRotate
{
    /// <summary>
    /// 托盘应用：菜单、接收固件方向指令、每秒 SYS 上报、串口租约。
    /// 方向判定已移至固件（唯一权威）：本端通过 CDC 收到 ROT 指令后只执行 DisplayRotation.Apply，
    /// 不再用 WinRT 加速度计做任何判定（旧 _accel/PoseClassifier/angle_offset 判定链已移除）。
    /// 关键：所有对话框通过隐藏宿主的 Invoke 编组到单一 STA UI 线程，杜绝跨线程弹框。
    /// </summary>
    internal sealed class TrayApp
    {
        private NotifyIcon _icon;
        private Form _uiHost;                       // 隐藏宿主，提供 UI 线程同步上下文
        private readonly CancellationTokenSource _stop = new CancellationTokenSource();
        private readonly SemaphoreSlim _cdcLease = new SemaphoreSlim(1, 1);
        private volatile int _lastReportedQuad = -1; // 固件最近报告的方向象限（0-3），仅用于状态显示
        private ToolStripMenuItem _flashMenuItem;   // 用菜单项禁用防重入（WinForm 原生，无需手动锁）

        public void Run()
        {
            AppLog.Write("run_tray: 进入, pid=" + System.Diagnostics.Process.GetCurrentProcess().Id);

            // 隐藏宿主：强制创建句柄，Application.Run() 提供消息泵；Invoke 编组到本线程
            _uiHost = new Form { ShowInTaskbar = false, WindowState = FormWindowState.Minimized, Opacity = 0 };
            _uiHost.CreateControl();

            var menu = new ContextMenuStrip();
            menu.Items.Add("显示状态", null, (s, e) => Task.Run(ShowStatus));
            menu.Items.Add("WiFi同步", null, (s, e) => Task.Run(() => OnUi(() => new WifiSyncForm(_cdcLease).ShowDialog())));
            _flashMenuItem = new ToolStripMenuItem("本地固件更新");
            _flashMenuItem.Click += (s, e) => OnLocalFlash();
            menu.Items.Add(_flashMenuItem);
            menu.Items.Add(new ToolStripSeparator());
            menu.Items.Add("打开日志", null, (s, e) => OpenLog());
            menu.Items.Add("退出", null, (s, e) => ExitApp());

            _icon = new NotifyIcon
            {
                Icon = LoadTrayIcon(),
                Text = "SensorAutoRotate 传感器转屏",
                ContextMenuStrip = menu,
                Visible = true
            };
            _icon.DoubleClick += (s, e) => Task.Run(ShowStatus);

            Task.Run(() => SysInfoLoop(_stop.Token));

            Application.Run();   // 纯消息循环，退出由 ExitApp -> Application.Exit
        }

        private void ExitApp()
        {
            AppLog.Write("托盘菜单: 退出");
            _stop.Cancel();
            if (_icon != null) { _icon.Visible = false; _icon.Dispose(); }
            Application.Exit();
        }

        // ---------- UI 线程编组 ----------
        private void OnUi(Action action)
        {
            if (_uiHost == null || _uiHost.IsDisposed) return;
            try
            {
                if (_uiHost.InvokeRequired) _uiHost.Invoke(action);
                else action();
            }
            catch (Exception ex) { AppLog.Write("UI编组异常: " + ex.Message); }
        }

        private T OnUi<T>(Func<T> func)
        {
            if (_uiHost == null || _uiHost.IsDisposed) return default(T);
            try
            {
                return _uiHost.InvokeRequired ? _uiHost.Invoke(func) : func();
            }
            catch (Exception ex) { AppLog.Write("UI编组异常: " + ex.Message); return default(T); }
        }

        private void PostUi(Action action)
        {
            if (_uiHost == null || _uiHost.IsDisposed) return;
            try
            {
                if (_uiHost.InvokeRequired) _uiHost.BeginInvoke(action);
                else action();
            }
            catch { }
        }

        // ---------- 执行固件报告的方向（Win 端不判定） ----------
        /// <summary>
        /// 固件每 1s（SYS 应答）及方向稳定变化时发一行 "ROT &lt;quad&gt;"。
        /// 固件是方向的唯一判定者，这里只把 quad 直接映射为 DMDO 执行。
        /// quad 0/1/2/3 = 0/90/180/270°，与 DisplayRotation 的 DMDO 索引一致。
        /// </summary>
        private void ApplyFirmwareRotation(int quad, CdcPort ser)
        {
            if (quad < 0 || quad > 3) return;

            bool changed = quad != _lastReportedQuad;
            _lastReportedQuad = quad;
            int cur = DisplayRotation.GetOrientation();
            if (!changed && cur == quad) return;   // 已一致且不新鲜，避免每秒刷日志

            AppLog.Write("固件报告方向 Q" + quad + " (" + DisplayRotation.Name(quad) +
                "), 当前显示器=" + DisplayRotation.Name(cur) + (changed ? " [新指令]" : " [周期校准]"));
            if (cur != quad)
            {
                int r = DisplayRotation.Apply(quad);
                AppLog.Write("执行固件方向 -> " + DisplayRotation.Name(quad) + ", r=" + r);
            }
        }

        /// <summary>
        /// 从串口当前缓冲里读出所有完整行，取最后一条有效的 ROT 指令。
        /// 不能只读一行：SYS 之后固件回 ROT，但缓冲里可能混着 ESP-IDF 日志行。
        /// </summary>
        private int? ReadRotationReport(CdcPort ser)
        {
            try
            {
                for (int i = 0; i < 40; i++)       // 上限保护，避免日志刷屏时死循环
                {
                    string line = ser.ReadRawLine();
                    if (line == null) break;        // 读到超时（无更多数据）
                    string t = line.Trim();
                    if (t.StartsWith("ROT ", StringComparison.Ordinal) &&
                        int.TryParse(t.Substring(4).Trim(), out int q) && q >= 0 && q <= 3)
                        return q;                    // 已 DiscardInBuffer，第一条即本次应答
                }
            }
            catch { }
            return null;
        }

        // ---------- 每秒 SYS 上报 ----------
        private void SysInfoLoop(CancellationToken ct)
        {
            HidKeepAlive keepalive = null;
            try { keepalive = HidKeepAlive.Start(); }
            catch (Exception ex) { AppLog.Write("PC状态 HID保活启动失败: " + ex.Message); }

            using (var metrics = new SystemMetrics())
            {
                if (!string.IsNullOrEmpty(metrics.PdhError)) AppLog.Write("PC状态 PDH 不可用: " + metrics.PdhError);
                if (metrics.VramTotal == 0) AppLog.Write("PC状态 未读到显存容量，显存占用将显示 0");
                AppLog.Write("PC状态上报已启动（1s 间隔）");

                CdcPort ser = null;
                string serPort = null;
                while (!ct.IsCancellationRequested)
                {
                    bool gotLease = _cdcLease.Wait(0);
                    try
                    {
                        if (!gotLease)
                        {
                            ClosePort(ref ser, ref serPort);   // 让出串口给刷机/WiFi
                        }
                        else
                        {
                            string port = CdcPortFinder.Find();
                            if (string.IsNullOrEmpty(port)) ClosePort(ref ser, ref serPort);
                            else
                            {
                                try
                                {
                                    if (ser == null || serPort != port)
                                    {
                                        ClosePort(ref ser, ref serPort);
                                        ser = CdcPort.Open(port, tries: 1, readTimeoutMs: 120, writeTimeoutMs: 800);
                                        serPort = port;
                                    }
                                    // 清掉上一轮残留的日志/旧 ROT，保证读到的是本次 SYS 触发的应答
                                    ser.DiscardInBuffer();
                                    ser.WriteRaw(metrics.SampleLine());

                                    // 固件收到 SYS 后会应答一行 ROT <quad>（唯一判定者）。
                                    // 顺便读走并执行；cdc_viewer 等其它程序可能也在读，取最新一条即可。
                                    int? quad = ReadRotationReport(ser);
                                    if (quad.HasValue) ApplyFirmwareRotation(quad.Value, ser);
                                }
                                catch (Exception ex)
                                {
                                    ClosePort(ref ser, ref serPort);
                                    ThrottledLog("PC状态上报失败: " + ex.Message);
                                }
                            }
                        }
                    }
                    finally { if (gotLease) _cdcLease.Release(); }
                    try { Task.Delay(1000, ct).Wait(ct); }
                    catch { break; }
                }
                ClosePort(ref ser, ref serPort);
            }
            keepalive?.Dispose();
        }

        private string _lastErr;
        private DateTime _lastErrTime = DateTime.MinValue;
        private void ThrottledLog(string msg)
        {
            if (msg == _lastErr && (DateTime.Now - _lastErrTime).TotalSeconds < 60) return;
            _lastErr = msg;
            _lastErrTime = DateTime.Now;
            AppLog.Write(msg);
        }

        private static void ClosePort(ref CdcPort ser, ref string port)
        {
            ser?.Dispose();
            ser = null;
            port = null;
        }

        // ---------- 菜单动作 ----------
        private void ShowStatus()
        {
            try
            {
                int cur = DisplayRotation.GetOrientation();
                int reported = _lastReportedQuad;
                string msg = string.Format(
                    "Win程序版本: {0}\n显示器方向: {1}\n固件报告方向: {2}\n判定方: 固件（本程序只执行）\n",
                    Application.ProductVersion,
                    DisplayRotation.Name(cur),
                    reported < 0 ? "暂未收到" : DisplayRotation.Name(reported) + " (Q" + reported + ")");
                OnUi(() => CopyableDialog.Info(msg));
            }
            catch (Exception ex) { OnUi(() => CopyableDialog.Info("状态读取异常: " + ex.Message)); }
        }

        private void OpenLog()
        {
            try { System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(AppLog.LogPath) { UseShellExecute = true }); }
            catch (Exception ex) { OnUi(() => CopyableDialog.Info("打开日志失败: " + ex.Message)); }
        }

        private void OnLocalFlash()
        {
            // 菜单 Click 本就在 UI 线程：直接同步弹原生文件框，不用 Task.Run / Invoke 绕行。
            // 防重入用 WinForm 原生方式 —— 禁用菜单项后无法再次点击，无需手动 _flashBusy 锁。
            _flashMenuItem.Enabled = false;
            AppLog.Write("本地固件更新: 菜单点击，进入流程");
            // LocalFlashFlow 返回 true 表示已启动后台传输，菜单项由后台任务结束时恢复；
            // 返回 false（取消/失败）则由这里立即恢复。
            bool bgStarted;
            try { bgStarted = LocalFlashFlow(); }
            catch (Exception ex)
            {
                AppLog.Write("本地固件更新异常: " + ex);
                CopyableDialog.Info("更新失败：" + ex.Message, "本地固件更新");
                bgStarted = false;
            }
            if (!bgStarted) RestoreFlashMenu();
        }

        private void RestoreFlashMenu()
        {
            PostUi(() =>
            {
                if (_flashMenuItem != null && !_flashMenuItem.IsDisposed)
                {
                    _flashMenuItem.Enabled = true;
                    AppLog.Write("本地固件更新: 菜单项恢复可用");
                }
            });
        }

        // 返回 true = 已启动后台 CDC 传输（菜单项由后台任务负责恢复）；false = 未启动（调用方恢复）
        private bool LocalFlashFlow()
        {
            string path;
            long size;
            string sha;
            try
            {
                AppLog.Write("本地固件更新: 等待选择固件文件");
                path = PickFirmware();   // UI 线程直接弹原生 OpenFileDialog
                if (path == null) { AppLog.Write("本地固件更新: 用户取消选择"); return false; }

                size = new FileInfo(path).Length;
                sha = FirmwareTransfer.Sha256File(path);
                if (size == 0 || size > 2L * 1024 * 1024)
                {
                    CopyableDialog.Info("固件大小异常（" + size + " 字节），设备单分区上限 2MB。", "本地固件更新");
                    return false;
                }
                AppLog.Write("本地固件更新: 已选 " + path + " (" + size + "B, SHA " + Trunc(sha, 16) + "…)");

                bool start = CopyableDialog.Show(
                    "将把本地固件写入设备（不经网络、无需按 BOOT）：\n" +
                    "文件：" + Path.GetFileName(path) + "\n大小：" + (size / 1024) + " KB\nSHA256：" + Trunc(sha, 24) + "…\n\n" +
                    "通过 CDC 串口传到设备备用 OTA 分区，校验通过后自动重启生效。\n" +
                    "传输期间请勿断开设备或关闭窗口；失败不会变砖。",
                    "本地固件更新", cancelText: "取消", okText: "开始传输") == DialogResult.OK;
                if (!start) { AppLog.Write("本地固件更新: 用户取消传输"); return false; }
            }
            catch (Exception ex)
            {
                AppLog.Write("本地固件更新选文件异常: " + ex);
                CopyableDialog.Info("选文件失败：" + ex.Message, "本地固件更新");
                return false;
            }

            // 用户已确认，此刻才抢租约。租约等待放后台线程，避免阻塞 UI 线程。
            AppLog.Write("本地固件更新: 启动 CDC 传输后台任务");
            Task.Run(() =>
            {
                try
                {
                    AppLog.Write("本地固件更新: 等待 CDC 串口租约…");
                    if (!_cdcLease.Wait(TimeSpan.FromSeconds(8)))
                    {
                        AppLog.Write("本地固件更新: 获取串口租约超时（SYS 上报可能卡住）");
                        PostUi(() => CopyableDialog.Info(
                            "串口正忙，无法开始传输。\n可能 PC 状态上报卡住了串口，请重启本程序后重试。", "本地固件更新"));
                        return;
                    }
                    AppLog.Write("本地固件更新: 已获取串口租约");
                    try { LocalFlashImpl(path, size, sha); }
                    finally
                    {
                        _cdcLease.Release();
                        AppLog.Write("本地固件更新: 已释放串口租约");
                    }
                }
                finally
                {
                    RestoreFlashMenu();   // 传输全程菜单项禁用，结束后恢复
                }
            });
            return true;
        }

        private void LocalFlashImpl(string path, long size, string sha)
        {
            FlashProgressForm win = null;
            try
            {
                string port = CdcPortFinder.Find();
                if (string.IsNullOrEmpty(port))
                    throw new Exception("未找到固件 CDC 串口（VID_303A/PID_1014），请确认设备已连接。");

                while (true)
                {
                    string expected = FirmwareTransfer.ParseVersion(Path.GetFileNameWithoutExtension(path));
                    string deviceSha = null;
                    try
                    {
                        OnUi(() => { win = new FlashProgressForm(); win.Show(); });
                        win.SetStatus("打开串口 " + port + "…");
                        using (var ser = CdcPort.Open(port))
                            deviceSha = FirmwareTransfer.Transfer(ser, path,
                                (d, t) => PostUi(() => win?.SetProgress(d, t)),
                                s => PostUi(() => win?.SetStatus(s)), win.Token);
                        AppLog.Write("本地固件更新: 传输完成 SHA " + deviceSha);

                        var result = FirmwareTransfer.WaitReboot(expected,
                            s => PostUi(() => win?.SetStatus(s)), win.Token);
                        CloseWin(win); win = null;
                        string finalMsg = result.msg + "\n\n本地 SHA256：" + sha + "\n设备 SHA256：" + deviceSha;
                        OnUi(() => CopyableDialog.Info(finalMsg, "本地固件更新"));
                        return;
                    }
                    catch (OperationCanceledException)
                    {
                        CloseWin(win); win = null;
                        return;   // 用户取消，不重试
                    }
                    catch (Exception ex)
                    {
                        AppLog.Write("本地固件更新失败: " + ex);
                        CloseWin(win); win = null;
                        bool retry = OnUi(() => CopyableDialog.Show(ex.Message + "\n\n是否重试？",
                            "本地固件更新失败", cancelText: "取消", okText: "重试") == DialogResult.OK);
                        if (!retry) return;
                    }
                }
            }
            catch (Exception ex)
            {
                AppLog.Write("本地固件更新异常: " + ex);
                CloseWin(win);
                OnUi(() => CopyableDialog.Info("更新失败：" + ex.Message, "本地固件更新"));
            }
        }

        private static string PickFirmware()
        {
            // 用标准无参 ShowDialog：模态对话框会自动置前并获得焦点。
            // 注意：绝不要用 Opacity=0 的隐藏窗口当 owner —— 那会让 UI 线程挂起，
            // Windows 判定 AppHang 后强关进程（2026-12-18 实际踩过这个坑）。
            // 默认目录 = 上次选择的固件所在文件夹（存 config.json，重启后仍保留）；
            // 首次使用默认 E:\Cmaker。
            string configPath = Path.Combine(AppLog.ConfigDir, "config.json");
            var cfg = AppConfig.Load(configPath);
            string initialDir = cfg.last_firmware_dir;
            if (string.IsNullOrEmpty(initialDir) || !Directory.Exists(initialDir))
            {
                initialDir = @"E:\Cmaker";
                if (!Directory.Exists(initialDir)) initialDir = AppLog.ConfigDir;
            }
            AppLog.Write("文件对话框: 即将 ShowDialog, 默认目录=" + initialDir);
            using (var dlg = new OpenFileDialog
            {
                Title = "选择固件文件",
                Filter = "固件镜像 (*.bin)|*.bin|所有文件 (*.*)|*.*",
                InitialDirectory = initialDir,
                CheckFileExists = true,
                AddExtension = true,
                RestoreDirectory = true
            })
            {
                var r = dlg.ShowDialog();
                AppLog.Write("文件对话框: 返回 " + r);
                if (r != DialogResult.OK) return null;

                // 记住本次所选文件所在目录，供下次使用。
                string dir = Path.GetDirectoryName(dlg.FileName);
                if (!string.IsNullOrEmpty(dir) && dir != cfg.last_firmware_dir)
                {
                    cfg.last_firmware_dir = dir;
                    cfg.Save(configPath);
                    AppLog.Write("文件对话框: 记住固件目录=" + dir);
                }
                return dlg.FileName;
            }
        }

        private static void CloseWin(Form win)
        {
            if (win == null || win.IsDisposed) return;
            try { win.BeginInvoke(new Action(() => { if (!win.IsDisposed) win.Close(); })); }
            catch { }
        }

        private static string Trunc(string s, int n) => s.Length <= n ? s : s.Substring(0, n);

        private static Icon LoadTrayIcon()
        {
            try
            {
                var asm = typeof(TrayApp).Assembly;
                using (var stream = asm.GetManifestResourceStream("SensorAutoRotate.TrayIcon.ico"))
                {
                    if (stream != null) return new Icon(stream);
                }
            }
            catch { }
            string ico = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "旋转屏幕.ico");
            if (File.Exists(ico)) return new Icon(ico);
            return SystemIcons.Application;
        }
    }
}
