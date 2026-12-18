using System;
using SensorAutoRotate.Config;

namespace SensorAutoRotate.Hardware
{
    /// <summary>姿态判定：g0/g90 双基准，纯数学。参数与 Python 版一致。</summary>
    internal static class PoseClassifier
    {
        public static readonly bool INVERT_ANGLE = false;   // 转动方向映射相反时改为 true
        public const double FLAT_THRESHOLD = 0.45;   // 垂直分量低于此值视为平放
        public const double EDGE_MARGIN = 25.0;      // 距 90° 扇区中心超过此角度不判定
        public const double G_MIN = 0.6, G_MAX = 1.5;

        public static double[] Unit(double[] v)
        {
            double mag = Math.Sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            return mag < 1e-6 ? null : new[] { v[0] / mag, v[1] / mag, v[2] / mag };
        }

        public static double[] Cross(double[] a, double[] b) => new[]
        {
            a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0]
        };

        /// <summary>归一化重力向量 -> DMDO 索引 0/1/2/3；无法判定返回 null。</summary>
        public static int? Classify(double[] g, AppConfig cfg)
        {
            if (!cfg.HasG0) return null;
            int offset = cfg.angle_offset;
            var g0 = Unit(cfg.g0.ToArray());
            double[] g90 = cfg.HasG90 ? Unit(cfg.g90.ToArray()) : null;

            if (g90 == null)
            {
                // 只标定了 0°：退化模式，仅判 0/180
                double dot = g[0] * g0[0] + g[1] * g0[1] + g[2] * g0[2];
                if (Math.Abs(dot) < 0.85) return null;
                return dot > 0 ? 0 : 2;
            }

            double a = g[0] * g0[0] + g[1] * g0[1] + g[2] * g0[2];
            double b = g[0] * g90[0] + g[1] * g90[1] + g[2] * g90[2];
            double mag = Math.Sqrt(a * a + b * b);
            if (mag < FLAT_THRESHOLD) return null;

            double theta = Math.Atan2(b, a) * 180.0 / Math.PI;
            if (INVERT_ANGLE) theta = -theta;
            int target = ((int)Math.Round(theta / 90.0) * 90 % 360 + 360) % 360;
            double err = Math.Abs(((theta - target + 180.0) % 360.0 + 360.0) % 360.0 - 180.0);
            if (err > EDGE_MARGIN) return null;
            return ((target + offset) % 360 + 360) % 360 / 90;
        }

        /// <summary>校验合模态范围并把向量归一化；失败返回 null。</summary>
        public static double[] NormalizeReading(double x, double y, double z)
        {
            double mag = Math.Sqrt(x * x + y * y + z * z);
            if (mag < 1e-6 || mag < G_MIN || mag > G_MAX) return null;
            return new[] { x / mag, y / mag, z / mag };
        }
    }
}
