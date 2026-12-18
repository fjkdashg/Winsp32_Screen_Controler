using System;
using System.IO;
using System.Text;
using SensorAutoRotate.Config;
using SensorAutoRotate.Hardware;

namespace SensorAutoRotate
{
    /// <summary>姿态判定实时诊断：连续采样，输出 g/a/b/θ/target 全过程。</summary>
    internal static class PoseDiag
    {
        public static void Run(string outPath)
        {
            var sb = new StringBuilder();
            var accel = new AccelerometerService();
            var cfg = AppConfig.Load(Path.Combine(AppLog.ConfigDir, "config.json"));

            sb.AppendLine("当前显示器 DMDO=" + DisplayRotation.GetOrientation() + " (" + DisplayRotation.Name(DisplayRotation.GetOrientation()) + ")");
            sb.AppendLine("angle_offset=" + cfg.angle_offset);
            sb.AppendLine("g0=" + Vec(cfg.g0) + "  g90=" + Vec(cfg.g90));
            sb.AppendLine("理论夹角(模长)=" + CrossMag(cfg));
            sb.AppendLine();

            double[] g0 = cfg.HasG0 ? PoseClassifier.Unit(cfg.g0.ToArray()) : null;
            double[] g90 = cfg.HasG90 ? PoseClassifier.Unit(cfg.g90.ToArray()) : null;

            // 连续采样 12 次，每 0.4s
            for (int i = 0; i < 12; i++)
            {
                double[] raw = accel.ReadRaw();
                if (raw == null)
                {
                    sb.AppendLine("#" + i + "  加速度计无读数");
                }
                else
                {
                    double mag = Math.Sqrt(raw[0] * raw[0] + raw[1] * raw[1] + raw[2] * raw[2]);
                    sb.AppendLine("#" + i + "  raw=(" + F(raw[0]) + "," + F(raw[1]) + "," + F(raw[2]) + ") |g|=" + F(mag));
                    if (g0 != null && g90 != null)
                    {
                        double a = raw[0] * g0[0] + raw[1] * g0[1] + raw[2] * g0[2];
                        double b = raw[0] * g90[0] + raw[1] * g90[1] + raw[2] * g90[2];
                        double h = Math.Sqrt(a * a + b * b);
                        double theta = Math.Atan2(b, a) * 180.0 / Math.PI;
                        int target = ((int)Math.Round(theta / 90.0) * 90 % 360 + 360) % 360;
                        double err = Math.Abs(((theta - target + 180.0) % 360.0 + 360.0) % 360.0 - 180.0);
                        double normMag = h / Math.Max(1e-6, mag);
                        string flat = normMag < PoseClassifier.FLAT_THRESHOLD ? "→ 平放保持" : "";
                        string edge = err > PoseClassifier.EDGE_MARGIN ? "→ 边界保持" : "";
                        int? cls = PoseClassifier.Classify(raw, cfg);
                        sb.AppendLine("        a=" + F(a) + " b=" + F(b) + " hypot=" + F(h) +
                            " (norm=" + F(normMag) + ") θ=" + F(theta) + "° target=" + target +
                            " err=" + F(err) + "° " + flat + edge + " classify=" + (cls?.ToString() ?? "null"));
                    }
                }
                System.Threading.Thread.Sleep(400);
            }

            File.WriteAllText(outPath, sb.ToString(), Encoding.UTF8);
        }

        private static string F(double v) => v.ToString("F3", System.Globalization.CultureInfo.InvariantCulture);
        private static string Vec(System.Collections.Generic.List<double> v) =>
            v == null ? "null" : "(" + string.Join(",", v.ConvertAll(F)) + ")";
        private static string CrossMag(AppConfig cfg)
        {
            if (!cfg.HasG0 || !cfg.HasG90) return "N/A";
            var g0 = PoseClassifier.Unit(cfg.g0.ToArray());
            var g90 = PoseClassifier.Unit(cfg.g90.ToArray());
            var n = PoseClassifier.Cross(g0, g90);
            return F(Math.Sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]));
        }
    }
}
