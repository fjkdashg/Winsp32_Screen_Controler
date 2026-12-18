using System;
using System.Threading;
using Windows.Devices.Sensors;

namespace SensorAutoRotate.Hardware
{
    /// <summary>
    /// WinRT 加速度计封装。设备 ID 只接受 VID_303A&PID_1014（当前固件），
    /// 避免 Windows 保留旧 devnode 导致 GetDefault() 拿到旧对象。
    /// </summary>
    internal sealed class AccelerometerService
    {
        private Accelerometer _accel;
        private readonly object _gate = new object();

        public double[] ReadG()
        {
            for (int attempt = 0; attempt < 3; attempt++)
            {
                var sensor = GetAccel(force: attempt > 0);
                if (sensor == null) return null;
                try
                {
                    var r = sensor.GetCurrentReading();
                    if (r == null)
                    {
                        lock (_gate) _accel = null;
                        Thread.Sleep(150);
                        continue;
                    }
                    double x = r.AccelerationX, y = r.AccelerationY, z = r.AccelerationZ;
                    return PoseClassifier.NormalizeReading(x, y, z);
                }
                catch (Exception ex)
                {
                    AppLogCompat.Log("read_g 异常(第" + (attempt + 1) + "次): " + ex.Message);
                    lock (_gate) _accel = null;
                    Thread.Sleep(300);
                }
            }
            return null;
        }

        /// <summary>读取原始加速度（未归一化），供诊断使用。</summary>
        public double[] ReadRaw()
        {
            var s = GetAccel(force: false);
            if (s == null) return null;
            try
            {
                var r = s.GetCurrentReading();
                if (r == null) return null;
                return new[] { r.AccelerationX, r.AccelerationY, r.AccelerationZ };
            }
            catch { return null; }
        }

        private Accelerometer GetAccel(bool force)
        {
            lock (_gate)
            {
                if (force) _accel = null;
                if (_accel != null) return _accel;

                Accelerometer s;
                try { s = Accelerometer.GetDefault(); }
                catch { return null; }
                if (s == null) return null;

                string devId = (s.DeviceId ?? "").ToUpperInvariant();
                if (devId.Length > 0 && !devId.Contains("VID_303A&PID_1014"))
                {
                    AppLogCompat.Log("忽略非当前固件传感器: " + Sub(devId, 100));
                    return null;
                }
                try
                {
                    var min = s.MinimumReportInterval;
                    s.ReportInterval = Math.Max(min, 100u);
                }
                catch { }
                _accel = s;
                return s;
            }
        }

        private static string Sub(string s, int n) => s.Length <= n ? s : s.Substring(0, n);
    }
}
