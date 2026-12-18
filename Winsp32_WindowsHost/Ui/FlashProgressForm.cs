using System;
using System.Drawing;
using System.Threading;
using System.Windows.Forms;

namespace SensorAutoRotate.Ui
{
    /// <summary>本地固件更新进度窗。非阻塞 Show()，通过 BeginInvoke 线程安全更新。</summary>
    internal sealed class FlashProgressForm : Form
    {
        private readonly Label _status;
        private readonly ProgressBar _bar;
        private readonly Label _pct;
        private readonly Button _cancel;
        private readonly CancellationTokenSource _cts = new CancellationTokenSource();

        /// <summary>用户点“取消”时触发，宿主据此调用 BackgroundWorker.CancelAsync()。</summary>
        public event Action CancelRequested;

        public CancellationToken Token => _cts.Token;
        public bool Cancelled => _cts.IsCancellationRequested;

        public FlashProgressForm(string title = "本地固件更新")
        {
            Text = title;
            StartPosition = FormStartPosition.CenterScreen;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MinimizeBox = false;
            MaximizeBox = false;
            ControlBox = true;
            ClientSize = new Size(420, 150);
            Padding = new Padding(14);

            _status = new Label { Text = "准备中…", Dock = DockStyle.Top, AutoSize = false, Height = 32 };
            _bar = new ProgressBar { Dock = DockStyle.Top, Height = 22, Minimum = 0, Maximum = 100, Value = 0 };
            _pct = new Label { Text = "0 / 0", Dock = DockStyle.Top, AutoSize = false, Height = 24, TextAlign = ContentAlignment.MiddleCenter };
            _cancel = new Button { Text = "取消", Dock = DockStyle.Bottom, Height = 32 };
            _cancel.Click += (s, e) =>
            {
                _cts.Cancel();
                CancelRequested?.Invoke();
                _cancel.Enabled = false;
                _status.Text = "正在取消…";
            };

            Controls.Add(_pct);
            Controls.Add(_bar);
            Controls.Add(_status);
            Controls.Add(_cancel);
        }

        public void SetStatus(string msg)
        {
            if (IsDisposed) return;
            try { BeginInvoke(new Action(() => { if (!IsDisposed) _status.Text = msg; })); }
            catch { }
        }

        public void SetProgress(int done, int total)
        {
            if (IsDisposed) return;
            try
            {
                BeginInvoke(new Action(() =>
                {
                    if (IsDisposed) return;
                    _bar.Maximum = Math.Max(1, total);
                    _bar.Value = Math.Min(_bar.Maximum, done);
                    _pct.Text = (done / 1024) + " / " + (total / 1024) + " KB  (" +
                                (total > 0 ? done * 100 / total : 0) + "%)";
                }));
            }
            catch { }
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            // 用户直接关窗也视为取消
            if (!_cts.IsCancellationRequested)
            {
                _cts.Cancel();
                CancelRequested?.Invoke();
            }
            base.OnFormClosing(e);
        }
    }
}
