using System;
using System.Drawing;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;
using SensorAutoRotate.Cdc;

namespace SensorAutoRotate.Ui
{
    /// <summary>WiFi 同步窗口：由固件扫描 2.4G 网络并回传，选择 SSID，输入密码，下发到设备。</summary>
    internal sealed class WifiSyncForm : Form
    {
        private readonly SemaphoreSlim _lease;                  // CDC 串口租约（与 SYS 上报互斥）
        private readonly ComboBox _ssidBox = new ComboBox { DropDownStyle = ComboBoxStyle.DropDown, Width = 300 };
        private readonly TextBox _pwdBox = new TextBox { UseSystemPasswordChar = true, Width = 300 };
        private readonly Button _refresh = new Button { Text = "刷新网络", Width = 100 };
        private readonly Button _submit = new Button { Text = "同步到设备", Width = 110 };
        private readonly Label _status = new Label { AutoSize = false, Height = 40, Dock = DockStyle.Bottom };

        public WifiSyncForm(SemaphoreSlim lease)
        {
            _lease = lease;
            Text = "WiFi 同步";
            StartPosition = FormStartPosition.CenterScreen;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MinimizeBox = false;
            MaximizeBox = false;
            ClientSize = new Size(440, 240);
            Padding = new Padding(12);

            var layout = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 2, RowCount = 3 };
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));

            layout.Controls.Add(new Label { Text = "SSID:", TextAlign = ContentAlignment.MiddleRight, Width = 70 }, 0, 0);
            layout.Controls.Add(_ssidBox, 1, 0);
            layout.Controls.Add(new Label { Text = "密码:", TextAlign = ContentAlignment.MiddleRight, Width = 70 }, 0, 1);
            layout.Controls.Add(_pwdBox, 1, 1);
            var btnPanel = new FlowLayoutPanel { FlowDirection = FlowDirection.RightToLeft, Dock = DockStyle.Fill };
            btnPanel.Controls.Add(_submit);
            btnPanel.Controls.Add(_refresh);
            layout.Controls.Add(btnPanel, 1, 2);

            Controls.Add(layout);
            Controls.Add(_status);

            _refresh.Click += (s, e) => RefreshNetworks();
            _submit.Click += async (s, e) => await Submit();
            RefreshNetworks();
        }

        private async void RefreshNetworks()
        {
            _status.Text = "正在让设备扫描 2.4G 网络（约需几秒）…";
            _refresh.Enabled = false;
            _submit.Enabled = false;
            try
            {
                // 扫描阻塞 1~3s，必须在后台线程跑，UI 不冻结。
                var r = await Task.Run(() => WifiSync.Scan(_lease));
                string current = _ssidBox.Text;
                _ssidBox.Items.Clear();
                foreach (var ap in r.aps)
                {
                    // 显示：SSID（信号强度 / 信道），按 rssi 从强到弱（固件已排序）
                    _ssidBox.Items.Add(string.Format("{0}  [{1} dBm, CH{2}]", ap.Ssid, ap.Rssi, ap.Channel));
                }
                if (!string.IsNullOrEmpty(current)) _ssidBox.Text = current;
                else if (_ssidBox.Items.Count > 0) _ssidBox.SelectedIndex = 0;
                _status.Text = (r.ok ? "" : "扫描异常：") + r.msg;
            }
            catch (Exception ex)
            {
                _status.Text = "扫描失败：" + ex.Message;
            }
            finally { _refresh.Enabled = true; _submit.Enabled = true; }
        }

        private async Task Submit()
        {
            string ssid = ExtractSsid(_ssidBox.Text);
            string pwd = _pwdBox.Text;
            if (string.IsNullOrWhiteSpace(ssid)) { _status.Text = "请选择或输入 SSID。"; return; }
            _submit.Enabled = false;
            _status.Text = "正在下发到设备…";
            var result = await Task.Run(() => WifiSync.Send(ssid, pwd, _lease));
            _status.Text = result.msg;
            _submit.Enabled = true;
        }

        /// <summary>下拉项形如 "SSID  [-55 dBm, CH6]"，下发时取中括号前的纯 SSID。</summary>
        private static string ExtractSsid(string text)
        {
            if (string.IsNullOrEmpty(text)) return "";
            int i = text.IndexOf("  [");
            return (i >= 0 ? text.Substring(0, i) : text).Trim();
        }
    }
}
