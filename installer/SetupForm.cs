// SPDX-License-Identifier: GPL-2.0-only
using System;
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Forms;

internal sealed class SetupForm : Form
{
    private static readonly Color Blue = Color.FromArgb(16, 88, 163);
    private static readonly Color Muted = Color.FromArgb(67, 86, 108);
    private readonly TextBox stock = new TextBox(), work = new TextBox(), output = new TextBox();
    private readonly CheckBox gpu = new CheckBox(), consent = new CheckBox();
    private readonly ComboBox model = new ComboBox();
    private readonly ProgressBar progress = new ProgressBar();
    private readonly Timer timer = new Timer();
    private readonly ConcurrentQueue<string> messages = new ConcurrentQueue<string>();
    private readonly bool hasV100;
    private readonly float scale;
    private readonly Button browseStock, browseWork, apply, cancel, report, benchmark, cpuLaunch, gpuLaunch;
    private readonly Label status;
    private bool busy, stopping, cpuReady, gpuReady;
    private string reportFile;

    public SetupForm(string initialStock, string initialWork, string info, bool v100)
    {
        hasV100 = v100;
        Text = "PrePoMax 3.0.0 | Solver patch setup";
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.None;
        using (Graphics g = CreateGraphics()) scale = g.DpiX / 96f;
        Font = new Font("Segoe UI", 10f);
        ForeColor = Color.FromArgb(24, 45, 69);
        BackColor = Color.FromArgb(241, 245, 250);
        Rectangle area = Screen.FromControl(this).WorkingArea;
        ClientSize = new Size(Math.Min(Px(862), area.Width - Px(24)),
                              Math.Min(Px(650), area.Height - Px(56)));
        MinimumSize = new Size(Math.Min(Px(730), Width), Math.Min(Px(500), Height));
        AutoScroll = true;

        var root = Grid(1);
        root.AutoSize = false;
        root.MinimumSize = new Size(Px(690), Px(510));
        AutoScrollMinSize = root.MinimumSize;
        root.Padding = new Padding(Px(18), Px(14), Px(18), Px(14));
        root.RowCount = 6;
        for (int i = 0; i < root.RowCount; i++)
            root.RowStyles.Add(i == 4 ? new RowStyle(SizeType.Percent, 100) : new RowStyle(SizeType.AutoSize));

        var header = Grid(2);
        var title = Caption("PrePoMax solver patch", true);
        title.Font = new Font(Font.FontFamily, 17f, FontStyle.Bold);
        header.Controls.Add(title, 0, 0);
        header.Controls.Add(Command("Prerequisites && terms", delegate { Guard(Engine.Details); }), 1, 0);
        var hardware = Caption(info ?? "", false);
        hardware.ForeColor = Muted;
        hardware.MaximumSize = new Size(Px(640), 0);
        header.Controls.Add(hardware, 0, 1);
        header.SetColumnSpan(hardware, 2);
        header.Margin = new Padding(0, 0, 0, Px(10));
        root.Controls.Add(header, 0, 0);

        var paths = Grid(3, 1);
        paths.Padding = new Padding(Px(10));
        paths.BackColor = Color.White;
        browseStock = PathRow(paths, 0, "PrePoMax 3.0.0 folder", stock, initialStock, false);
        browseWork = PathRow(paths, 1, "Workspace and cache", work, initialWork, true);
        paths.Controls.Add(Caption("Solver", true), 0, 2);
        gpu.Text = "Include V100 support alongside the CPU solver";
        gpu.Checked = v100;
        gpu.AutoSize = true;
        gpu.Anchor = AnchorStyles.Left;
        Control solver = v100 ? (Control)gpu : Caption("CPU only   /   No V100 detected", false);
        paths.Controls.Add(solver, 1, 2);
        paths.SetColumnSpan(solver, 2);
        root.Controls.Add(paths, 0, 1);

        var actions = Grid(2);
        actions.Margin = new Padding(0, Px(8), 0, Px(8));
        consent.Text = "Allow downloads of verified build tools and solver sources.";
        consent.AutoSize = true;
        consent.Anchor = AnchorStyles.Left;
        actions.Controls.Add(consent, 0, 0);
        var hint = Caption("Review the prerequisites and terms first. No telemetry.", false);
        hint.ForeColor = Muted;
        actions.Controls.Add(hint, 0, 1);
        apply = Command("Apply patch and test", delegate { Run(""); });
        apply.ForeColor = Color.White;
        apply.Font = new Font(Font, FontStyle.Bold);
        actions.Controls.Add(apply, 1, 0);
        actions.SetRowSpan(apply, 2);
        root.Controls.Add(actions, 0, 2);

        var tools = Grid(3);
        status = Caption("", true);
        status.AccessibleName = "Task status";
        tools.Controls.Add(status, 0, 0);
        cancel = Command("Cancel", Stop);
        report = Command("Open report", delegate { Guard(delegate {
            if (!File.Exists(reportFile)) throw new FileNotFoundException("The report is no longer available.");
            Process.Start(new ProcessStartInfo(reportFile) { UseShellExecute = true });
        }); });
        tools.Controls.Add(cancel, 1, 0);
        tools.Controls.Add(report, 2, 0);
        progress.Dock = DockStyle.Fill;
        progress.Height = Px(5);
        progress.Margin = new Padding(Px(3), Px(3), Px(3), Px(5));
        tools.Controls.Add(progress, 0, 1);
        tools.SetColumnSpan(progress, 3);
        root.Controls.Add(tools, 0, 3);

        output.Multiline = true;
        output.ReadOnly = true;
        output.AccessibleName = "Activity and results";
        output.ScrollBars = ScrollBars.Vertical;
        output.Dock = DockStyle.Fill;
        output.Font = new Font("Consolas", 10f);
        output.BorderStyle = BorderStyle.FixedSingle;
        output.BackColor = Color.White;
        root.Controls.Add(output, 0, 4);

        var footer = Grid(5, 2);
        footer.Margin = new Padding(0, Px(8), 0, 0);
        model.DropDownStyle = ComboBoxStyle.DropDownList;
        model.AccessibleName = "Benchmark model";
        model.Items.AddRange(new object[] { "Flexure", "Plate", "Flange", "Beam", "Contact" });
        model.SelectedIndex = 0;
        model.Width = Px(125);
        model.Anchor = AnchorStyles.Left;
        footer.Controls.Add(model, 0, 0);
        benchmark = Command("Run benchmark", delegate { Run((string)model.SelectedItem); });
        footer.Controls.Add(benchmark, 1, 0);
        cpuLaunch = Command("Launch CPU", delegate { Guard(delegate { Engine.Launch(Workspace, false); }); });
        gpuLaunch = Command("Launch V100", delegate { Guard(delegate { Engine.Launch(Workspace, true); }); });
        footer.Controls.Add(cpuLaunch, 3, 0);
        if (v100) footer.Controls.Add(gpuLaunch, 4, 0);
        root.Controls.Add(footer, 0, 5);
        Controls.Add(root);

        timer.Interval = 120;
        timer.Tick += delegate { FlushMessages(); };
        Disposed += delegate { timer.Dispose(); };
        work.TextChanged += delegate { reportFile = null; CheckWorkspace(true); };
        stock.TextChanged += delegate { UpdateCommands(); };
        consent.CheckedChanged += delegate { UpdateCommands(); };
        gpu.CheckedChanged += delegate { UpdateCommands(); };
        CheckWorkspace(true);
    }

    private int Px(int value) { return (int)Math.Round(value * scale); }

    private static TableLayoutPanel Grid(int columns, int stretch = 0)
    {
        var grid = new TableLayoutPanel {
            ColumnCount = columns, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Dock = DockStyle.Fill, Margin = Padding.Empty
        };
        for (int i = 0; i < columns; i++)
            grid.ColumnStyles.Add(i == stretch ? new ColumnStyle(SizeType.Percent, 100) : new ColumnStyle(SizeType.AutoSize));
        return grid;
    }

    private Label Caption(string value, bool bold)
    {
        return new Label {
            Text = value, AutoSize = true, UseMnemonic = false, Anchor = AnchorStyles.Left,
            Font = bold ? new Font(Font, FontStyle.Bold) : Font
        };
    }

    private Button Command(string label, Action action)
    {
        var button = new Button {
            Text = label, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            FlatStyle = FlatStyle.Flat, BackColor = Color.White, ForeColor = Blue,
            Padding = new Padding(Px(9), Px(3), Px(9), Px(3)), Anchor = AnchorStyles.Right
        };
        button.FlatAppearance.BorderColor = Color.FromArgb(176, 195, 216);
        button.Click += delegate { action(); };
        return button;
    }

    private Button PathRow(TableLayoutPanel grid, int row, string label, TextBox field, string value, bool create)
    {
        field.Text = value ?? "";
        field.Anchor = AnchorStyles.Left | AnchorStyles.Right;
        field.AccessibleName = label;
        var button = Command("Browse...", delegate {
            using (var picker = new FolderBrowserDialog {
                Description = create ? "Select a folder for the workspace and cache." : "Select the existing PrePoMax 3.0.0 folder.",
                SelectedPath = Clean(field), ShowNewFolderButton = create
            }) {
                if (picker.ShowDialog(this) == DialogResult.OK) field.Text = picker.SelectedPath;
            }
        });
        button.AccessibleName = "Browse for " + label;
        grid.Controls.Add(Caption(label, true), 0, row);
        grid.Controls.Add(field, 1, row);
        grid.Controls.Add(button, 2, row);
        return button;
    }

    private static string Clean(TextBox field) { return field.Text.Trim().Trim('"'); }
    private string Workspace { get { return Clean(work); } }

    private void CheckWorkspace(bool showHint)
    {
        cpuReady = gpuReady = false;
        if (showHint) output.Text = "Apply the patch to run a short test. After setup, launch PrePoMax or choose a benchmark.";
        try {
            if (Workspace.Length > 0) {
                cpuReady = Engine.Ready(Workspace, false);
                gpuReady = hasV100 && Engine.Ready(Workspace, true);
                if (showHint && cpuReady) {
                    output.Text = "This workspace has an installed solver. Use the launch buttons below.\r\n" +
                        "To run a benchmark, tick the download box and select a model. Cached downloads are verified and reused.";
                    if (hasV100 && !gpuReady)
                        output.AppendText("\r\nClear the V100 checkbox for a CPU benchmark or apply the patch to add V100 support.");
                }
            }
        } catch (Exception ex) { output.AppendText("\r\nCould not check the workspace. " + ex.Message); }
        status.Text = cpuReady ? (gpuReady ? "CPU and V100 ready" : "CPU ready") : "Setup activity";
        UpdateCommands();
    }

    private void UpdateCommands()
    {
        stock.Enabled = work.Enabled = browseStock.Enabled = browseWork.Enabled = !busy;
        gpu.Enabled = consent.Enabled = !busy;
        apply.Enabled = !busy && consent.Checked && Workspace.Length > 0 && Clean(stock).Length > 0;
        apply.BackColor = apply.FlatAppearance.BorderColor = apply.Enabled ? Blue : Color.FromArgb(212, 225, 240);
        cpuLaunch.Enabled = !busy && cpuReady;
        gpuLaunch.Enabled = !busy && gpuReady;
        benchmark.Enabled = model.Enabled = !busy && consent.Checked && cpuReady && (!gpu.Checked || gpuReady);
        cancel.Enabled = busy && !stopping;
        report.Enabled = !busy && reportFile != null;
    }

    private async void Run(string test)
    {
        if (busy) return;
        string source = Clean(stock), target = Workspace;
        bool useGpu = gpu.Checked;
        if (test.Length == 0 && !Directory.Exists(source)) {
            MessageBox.Show(this, "Select the folder containing PrePoMax 3.0.0.", Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
            stock.Focus();
            return;
        }
        if (test.Length > 0 && MessageBox.Show(this,
            "Compare " + test + " using the original solver and " +
            (useGpu ? "the CPU and V100 patches" : "the CPU patch") + "?\r\n\r\n" +
            "Large benchmarks can take a long time and use substantial memory and disk space.",
            "Run benchmark", MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2) != DialogResult.Yes) return;

        busy = true;
        stopping = false;
        reportFile = null;
        UpdateCommands();
        output.Clear();
        status.Text = test.Length == 0 ? "Applying patch and testing..." : "Running " + test + "...";
        progress.Value = 0;
        progress.Style = ProgressBarStyle.Marquee;
        timer.Start();
        string result;
        try {
            string folder = await Task.Run(() => Engine.Run(source, target, useGpu, test, messages.Enqueue));
            FlushMessages();
            string html = Path.Combine(folder, "report.html");
            if (File.Exists(html)) reportFile = html;
            progress.Value = progress.Maximum;
            result = test.Length == 0 ? "Patch applied and tested" : test + " benchmark complete";
            try {
                string summary = File.ReadAllText(Path.Combine(folder, "summary.txt")).Replace("\r\n","\n").Replace("\n","\r\n");
                output.Text = summary;
                output.SelectionStart = 0;
            }
            catch (Exception ex) { output.AppendText("\r\nCould not read the summary. " + ex.Message); }
            output.AppendText("\r\nResults folder: " + folder + "\r\n");
            output.SelectionStart = 0; output.ScrollToCaret();
        } catch (Exception ex) {
            FlushMessages();
            result = stopping || ex is OperationCanceledException ? "Cancelled" : "Task failed";
            output.AppendText("\r\n" + result + "\r\n" + ex.Message + "\r\n");
        } finally {
            timer.Stop();
            progress.Style = ProgressBarStyle.Blocks;
            busy = false;
            CheckWorkspace(false);
        }
        status.Text = result;
    }

    private void FlushMessages()
    {
        var batch = new StringBuilder();
        string line;
        while (messages.TryDequeue(out line)) batch.AppendLine(line);
        if (batch.Length == 0) return;
        if (output.TextLength > 100000) output.Text = output.Text.Substring(output.TextLength - 50000);
        output.AppendText(batch.ToString());
    }

    private void Stop()
    {
        if (!busy || stopping) return;
        stopping = true;
        status.Text = "Cancelling...";
        UpdateCommands();
        try { Engine.Cancel(); }
        catch (Exception ex) {
            stopping = false;
            status.Text = "Could not cancel";
            output.AppendText("\r\n" + ex.Message + "\r\n");
            UpdateCommands();
        }
    }

    protected override void OnFormClosing(FormClosingEventArgs e)
    {
        if (busy && e.CloseReason == CloseReason.UserClosing) {
            e.Cancel = true;
            if (!stopping && MessageBox.Show(this, "Cancel the running task? The window will stay open to show the result.", Text,
                MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) == DialogResult.Yes) Stop();
        }
        base.OnFormClosing(e);
    }

    private void Guard(Action action)
    {
        try { action(); }
        catch (Exception ex) { MessageBox.Show(this, ex.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error); }
    }
}
