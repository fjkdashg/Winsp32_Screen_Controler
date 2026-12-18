using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;

namespace SensorAutoRotate.Config
{
    /// <summary>与 Python 版 config.json 完全兼容的配置对象。字段缺失时保留默认值。</summary>
    public sealed class AppConfig
    {
        public List<double> g0 { get; set; }
        public List<double> g90 { get; set; }
        public int angle_offset { get; set; } = 0;
        /// <summary>上次选择固件文件的目录，作为文件框默认路径；首次默认 E:\Cmaker。</summary>
        public string last_firmware_dir { get; set; } = @"E:\Cmaker";

        public bool HasG0 => g0 != null && g0.Count == 3;
        public bool HasG90 => g90 != null && g90.Count == 3;

        public static AppConfig Load(string path)
        {
            try
            {
                if (!File.Exists(path)) return new AppConfig();
                var json = File.ReadAllText(path);
                return JsonSerializer.Deserialize<AppConfig>(json) ?? new AppConfig();
            }
            catch
            {
                return new AppConfig();
            }
        }

        public void Save(string path)
        {
            try
            {
                var dir = Path.GetDirectoryName(path);
                if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
                var json = JsonSerializer.Serialize(this, new JsonSerializerOptions
                {
                    WriteIndented = true,
                    PropertyNamingPolicy = null   // 保持 g0/g90/angle_offset 原名
                });
                File.WriteAllText(path, json);
            }
            catch (Exception ex)
            {
                AppLog.Write("保存配置失败: " + ex.Message);
            }
        }
    }

    /// <summary>按日分文件的日志，自动清理 2 天前的 log-*.txt，与 Python 版一致。</summary>
    public static class AppLog
    {
        private static readonly object _lock = new object();
        private static string _dir;
        private static DateTime _lastCleanupDay = DateTime.MinValue;

        public static string ConfigDir => _dir;
        public static string LogPath => Path.Combine(_dir ?? ".", "log-" + DateTime.Now.ToString("yyyyMMdd") + ".txt");

        public static void Init(string dir)
        {
            _dir = dir;
            try { Directory.CreateDirectory(dir); } catch { }
        }

        private static void CleanupIfNeeded()
        {
            var today = DateTime.Today;
            if (_lastCleanupDay == today || _dir == null) return;
            lock (_lock)
            {
                if (_lastCleanupDay == today) return;
                _lastCleanupDay = today;
                try
                {
                    var cutoff = today.AddDays(-2);   // 保留今天+昨天
                    foreach (var f in Directory.GetFiles(_dir, "log-*.txt"))
                    {
                        var name = Path.GetFileNameWithoutExtension(f); // log-YYYYMMDD
                        var datePart = name.Length >= 9 ? name.Substring(4) : "";
                        if (DateTime.TryParseExact(datePart, "yyyyMMdd",
                                System.Globalization.CultureInfo.InvariantCulture,
                                System.Globalization.DateTimeStyles.None, out var d) && d < cutoff)
                        {
                            try { File.Delete(f); } catch { }
                        }
                    }
                }
                catch { }
            }
        }

        public static void Write(string msg)
        {
            if (_dir == null) return;
            try
            {
                CleanupIfNeeded();
                lock (_lock)
                {
                    var line = string.Format("[{0:yyyy-MM-dd HH:mm:ss}] {1}",
                        DateTime.Now, msg);
                    File.AppendAllText(LogPath, line + Environment.NewLine);
                }
            }
            catch { }
        }
    }
}
