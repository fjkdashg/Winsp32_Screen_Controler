using System;
using System.Drawing;
using System.Windows.Forms;

namespace SensorAutoRotate.Ui
{
    /// <summary>可复制文本的对话框，替代 Python 版 copyable_dialog / info_box。</summary>
    internal static class CopyableDialog
    {
        public static DialogResult Show(string text, string title = "SensorAutoRotate",
            string cancelText = null, string okText = "确定")
        {
            using (var form = new Form())
            {
                form.Text = title;
                form.StartPosition = FormStartPosition.CenterScreen;
                form.FormBorderStyle = FormBorderStyle.FixedDialog;
                form.MinimizeBox = false;
                form.MaximizeBox = false;
                form.TopMost = true;
                form.Padding = new Padding(12);

                var tb = new TextBox
                {
                    Multiline = true,
                    ReadOnly = true,
                    Text = text,
                    Dock = DockStyle.Fill,
                    Font = new Font("Consolas", 9f),
                    BackColor = SystemColors.Window,
                    BorderStyle = BorderStyle.FixedSingle,
                    WordWrap = true,
                    ScrollBars = ScrollBars.Vertical
                };

                var panel = new FlowLayoutPanel
                {
                    Dock = DockStyle.Bottom,
                    FlowDirection = FlowDirection.RightToLeft,
                    Height = 42,
                    Padding = new Padding(0, 6, 0, 0)
                };
                var ok = new Button { Text = okText, DialogResult = DialogResult.OK, Width = 90, Height = 30 };
                panel.Controls.Add(ok);
                if (cancelText != null)
                {
                    var cancel = new Button { Text = cancelText, DialogResult = DialogResult.Cancel, Width = 90, Height = 30 };
                    panel.Controls.Add(cancel);
                }

                form.Controls.Add(tb);
                form.Controls.Add(panel);
                form.AcceptButton = ok;
                form.ClientSize = new Size(460, Math.Min(360, 100 + text.Length / 2));
                if (cancelText != null) form.CancelButton = panel.Controls[panel.Controls.Count - 1] as Button;
                return form.ShowDialog();
            }
        }

        public static void Info(string text, string title = "SensorAutoRotate") => Show(text, title);
    }
}
