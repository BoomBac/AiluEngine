using System.Diagnostics;
using System.Text.Json;

namespace Ailu.BuildUI;

internal sealed class BuildForm : Form
{
    private readonly TextBox _projectPath = new();
    private readonly TextBox _buildToolPath = new();
    private readonly TextBox _outputPath = new();
    private readonly TextBox _engineRoot = new();
    private readonly TextBox _playerPath = new();
    private readonly TextBox _engineConfigPath = new();
    private readonly TextBox _reportPath = new();
    private readonly TextBox _buildId = new();
    private readonly ComboBox _command = new();
    private readonly ComboBox _profile = new();
    private readonly CheckBox _buildPlayer = new();
    private readonly CheckBox _rebuildAssets = new();
    private readonly CheckBox _runAfterBuild = new();
    private readonly CheckBox _clean = new();
    private readonly CheckBox _private_run = new();
    private CancellationTokenSource? _run_copy_cancel;
    private readonly Button _runButton = new();
    private readonly Button _cancelButton = new();
    private readonly ProgressBar _progress = new();
    private readonly Label _status = new();
    private readonly TextBox _log = new();
    private Process? _process;
    private bool _run_after_build;
    private bool _cancel_requested;
    private bool _close_after_cancel;
    private bool _output_path_explicit;
    private bool _setting_output_path;
    private string _published_package_path = "";

    public BuildForm()
    {
        Text = "AiluBuild";
        MinimumSize = new Size(820, 620);
        Size = new Size(980, 720);
        StartPosition = FormStartPosition.CenterScreen;
        BuildLayout();
        _command.Items.AddRange(["build", "validate", "collect", "verify"]);
        _command.SelectedIndex = 0;
        _buildToolPath.Text = FindDefaultBuildTool();
        UpdateCommandState();
        _command.SelectedIndexChanged += (_, _) => UpdateCommandState();
        _projectPath.TextChanged += (_, _) =>
        {
            _published_package_path = "";
            RefreshProfiles();
        };
        _profile.SelectedIndexChanged += (_, _) =>
        {
            _published_package_path = "";
            UpdateDefaultOutputPath();
        };
        _outputPath.TextChanged += (_, _) =>
        {
            if (!_setting_output_path)
            {
                _output_path_explicit = true;
                _published_package_path = "";
            }
        };
        FormClosing += (_, event_args) =>
        {
            if (_run_copy_cancel is not null)
            {
                event_args.Cancel = true;
                _close_after_cancel = true;
                _run_copy_cancel.Cancel();
                return;
            }
            if (_process is not { HasExited: false }) return;
            event_args.Cancel = true;
            _close_after_cancel = true;
            CancelProcess();
        };
    }

    private void BuildLayout()
    {
        var root = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(12), ColumnCount = 3, RowCount = 10 };
        root.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 120));
        root.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        root.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 100));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 36));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 36));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 36));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 36));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 36));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 120));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 36));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 34));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 34));
        root.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        Controls.Add(root);

        AddPathRow(root, 0, "Project", _projectPath, "Browse...", BrowseProject);
        AddPathRow(root, 1, "AiluBuild.exe", _buildToolPath, "Browse...", BrowseBuildTool);
        AddRowLabel(root, 2, "Command");
        _command.Dock = DockStyle.Fill;
        root.Controls.Add(_command, 1, 2);
        AddPathRow(root, 3, "Profile", _profile, "Refresh", RefreshProfiles);
        AddPathRow(root, 4, "Output / Package", _outputPath, "Browse...", BrowseOutput);

        var advanced = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 4, RowCount = 3, Padding = new Padding(4) };
        advanced.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 95));
        advanced.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
        advanced.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 105));
        advanced.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
        for (var row = 0; row < 3; ++row)
            advanced.RowStyles.Add(new RowStyle(SizeType.Percent, 33.3f));
        advanced.Controls.Add(new Label { Text = "Engine root", Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft }, 0, 0);
        advanced.Controls.Add(_engineRoot, 1, 0);
        advanced.Controls.Add(new Label { Text = "Player", Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft }, 2, 0);
        advanced.Controls.Add(_playerPath, 3, 0);
        advanced.Controls.Add(new Label { Text = "Engine config", Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft }, 0, 1);
        advanced.Controls.Add(_engineConfigPath, 1, 1);
        advanced.Controls.Add(new Label { Text = "Report file", Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft }, 2, 1);
        advanced.Controls.Add(_reportPath, 3, 1);
        advanced.Controls.Add(new Label { Text = "Build ID", Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft }, 0, 2);
        advanced.Controls.Add(_buildId, 1, 2);
        _clean.Text = "Clean";
        advanced.Controls.Add(_clean, 2, 2);
        var advanced_box = new GroupBox { Text = "Advanced CLI options", Dock = DockStyle.Fill };
        advanced_box.Controls.Add(advanced);
        root.Controls.Add(advanced_box, 0, 5);
        root.SetColumnSpan(advanced_box, 3);

        var options = new FlowLayoutPanel { Dock = DockStyle.Fill, WrapContents = false, AutoScroll = true };
        _buildPlayer.Text = "Build Player";
        _buildPlayer.Checked = true;
        _rebuildAssets.Text = "Rebuild assets";
        _runAfterBuild.Text = "Run after build";
        _private_run.Text = "Private run copy";
        _private_run.AutoSize = true;
        options.Controls.AddRange([_buildPlayer, _rebuildAssets, _runAfterBuild, _private_run]);
        root.Controls.Add(options, 1, 6);
        root.SetColumnSpan(options, 2);

        var buttons = new FlowLayoutPanel { Dock = DockStyle.Fill, WrapContents = false };
        _runButton.Text = "Run";
        _runButton.Width = 100;
        _runButton.Click += async (_, _) => await RunCommandAsync();
        _cancelButton.Text = "Cancel";
        _cancelButton.Width = 100;
        _cancelButton.Enabled = false;
        _cancelButton.Click += (_, _) => CancelProcess();
        var open_folder = new Button { Text = "Open Output", Width = 110 };
        open_folder.Click += (_, _) => OpenOutputFolder();
        var report_history = new Button { Text = "Report History", Width = 110 };
        report_history.Click += (_, _) => ShowReportHistory();
        buttons.Controls.AddRange([_runButton, _cancelButton, open_folder, report_history]);
        root.Controls.Add(buttons, 1, 7);
        root.SetColumnSpan(buttons, 2);

        _progress.Dock = DockStyle.Fill;
        _progress.Style = ProgressBarStyle.Continuous;
        root.Controls.Add(_progress, 1, 8);
        _status.Text = "Ready";
        _status.AutoEllipsis = true;
        _status.Dock = DockStyle.Fill;
        root.Controls.Add(_status, 2, 8);

        _log.Multiline = true;
        _log.ReadOnly = true;
        _log.ScrollBars = ScrollBars.Both;
        _log.WordWrap = false;
        _log.Dock = DockStyle.Fill;
        root.Controls.Add(_log, 0, 9);
        root.SetColumnSpan(_log, 3);
    }

    private static void AddRowLabel(TableLayoutPanel root, int row, string text)
    {
        root.Controls.Add(new Label { Text = text, Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft }, 0, row);
    }

    private void AddPathRow(TableLayoutPanel root, int row, string label, Control input, string button_text, Action browse)
    {
        AddRowLabel(root, row, label);
        input.Dock = DockStyle.Fill;
        root.Controls.Add(input, 1, row);
        var button = new Button { Text = button_text, Dock = DockStyle.Fill };
        button.Click += (_, _) => browse();
        root.Controls.Add(button, 2, row);
    }

    private void BrowseProject()
    {
        using var dialog = new OpenFileDialog { Filter = "Ailu project (*.ailuproject)|*.ailuproject" };
        if (dialog.ShowDialog(this) == DialogResult.OK)
        {
            _output_path_explicit = false;
            _projectPath.Text = dialog.FileName;
        }
    }

    private void BrowseBuildTool()
    {
        using var dialog = new OpenFileDialog { Filter = "AiluBuild (AiluBuild.exe)|AiluBuild.exe|Executable (*.exe)|*.exe" };
        if (dialog.ShowDialog(this) == DialogResult.OK)
            _buildToolPath.Text = dialog.FileName;
    }

    private void BrowseOutput()
    {
        if (_command.Text == "verify")
        {
            using var dialog = new FolderBrowserDialog();
            if (dialog.ShowDialog(this) == DialogResult.OK)
                _outputPath.Text = dialog.SelectedPath;
            return;
        }
        using var folder = new FolderBrowserDialog();
        if (folder.ShowDialog(this) == DialogResult.OK)
            _outputPath.Text = folder.SelectedPath;
    }

    private void RefreshProfiles()
    {
        var selected = _profile.Text;
        _profile.Items.Clear();
        var project_file = _projectPath.Text.Trim();
        if (!File.Exists(project_file))
            return;
        var config = Path.Combine(GetProjectDirectory(project_file, "_config_directory", "Config"), "BuildProfiles.json");
        try
        {
            using var document = JsonDocument.Parse(File.ReadAllText(config));
            if (document.RootElement.TryGetProperty("profiles", out var profiles) && profiles.ValueKind == JsonValueKind.Object)
                foreach (var profile in profiles.EnumerateObject())
                    _profile.Items.Add(profile.Name);
        }
        catch (Exception error) when (error is IOException or JsonException or UnauthorizedAccessException)
        {
            AppendLog($"Could not read BuildProfiles.json: {error.Message}");
        }
        if (_profile.Items.Count > 0)
            _profile.SelectedItem = _profile.Items.Contains(selected) ? selected : _profile.Items[0];
        UpdateDefaultOutputPath();
    }

    private void UpdateDefaultOutputPath()
    {
        if (_output_path_explicit || _command.Text != "build" || string.IsNullOrWhiteSpace(_profile.Text) ||
            !File.Exists(_projectPath.Text))
            return;
        var build_directory = GetProjectDirectory(_projectPath.Text, "_build_directory", "Build");
        SetOutputPath(Path.Combine(build_directory, "Windows-x64", _profile.Text));
    }

    private string GetProjectDirectory(string project_file, string property_name, string fallback)
    {
        var project_root = Path.GetDirectoryName(Path.GetFullPath(project_file)) ?? "";
        try
        {
            using var document = JsonDocument.Parse(File.ReadAllText(project_file));
            if (document.RootElement.TryGetProperty(property_name, out var property) &&
                property.ValueKind == JsonValueKind.String && !string.IsNullOrWhiteSpace(property.GetString()))
            {
                var value = property.GetString()!;
                return Path.GetFullPath(Path.IsPathRooted(value) ? value : Path.Combine(project_root, value));
            }
        }
        catch (Exception error) when (error is IOException or JsonException or UnauthorizedAccessException)
        {
            AppendLog($"Could not read {property_name} from project descriptor: {error.Message}");
        }
        return Path.GetFullPath(Path.Combine(project_root, fallback));
    }

    private void SetOutputPath(string path)
    {
        _setting_output_path = true;
        try
        {
            _outputPath.Text = path;
        }
        finally
        {
            _setting_output_path = false;
        }
    }

    private void UpdateCommandState()
    {
        var verify = _command.Text == "verify";
        _projectPath.Enabled = !verify;
        _profile.Enabled = !verify;
        _buildPlayer.Enabled = _command.Text == "build";
        _rebuildAssets.Enabled = _command.Text == "build";
        _runAfterBuild.Enabled = _command.Text == "build";
        _private_run.Enabled = _command.Text == "build";
        if (!verify)
        {
            if (_command.Text == "build")
                UpdateDefaultOutputPath();
            RefreshProfiles();
        }
        else
        {
            _output_path_explicit = false;
            SetOutputPath("");
        }
    }

    private async Task RunCommandAsync()
    {
        if (_process is not null)
            return;
        if (!File.Exists(_buildToolPath.Text))
        {
            MessageBox.Show(this, "Select a valid AiluBuild.exe.", "AiluBuild", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return;
        }
        if (_command.Text != "verify" && (!File.Exists(_projectPath.Text) || string.IsNullOrWhiteSpace(_profile.Text)))
        {
            MessageBox.Show(this, "Select a project and build profile.", "AiluBuild", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return;
        }
        var start = new ProcessStartInfo(_buildToolPath.Text) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
        start.ArgumentList.Add(_command.Text);
        if (_command.Text == "verify")
        {
            if (string.IsNullOrWhiteSpace(_outputPath.Text))
                return;
            start.ArgumentList.Add("--package");
            start.ArgumentList.Add(_outputPath.Text);
            AddOptionalArgument(start, "--report", _reportPath.Text);
        }
        else
        {
            start.ArgumentList.Add("--project");
            start.ArgumentList.Add(_projectPath.Text);
            start.ArgumentList.Add("--profile");
            start.ArgumentList.Add(_profile.Text);
            start.ArgumentList.Add("--events=jsonl");
            AddOptionalArgument(start, "--engine-root", _engineRoot.Text);
            if (_command.Text == "build")
                AddOptionalArgument(start, "--player", _playerPath.Text);
            AddOptionalArgument(start, "--engine-config", _engineConfigPath.Text);
            if (_command.Text != "collect")
                if (_command.Text != "collect")
                AddOptionalArgument(start, "--report", _reportPath.Text);
            AddOptionalArgument(start, "--build-id", _buildId.Text);
            if (_command.Text == "collect")
            {
                var report_path = !string.IsNullOrWhiteSpace(_reportPath.Text) ? _reportPath.Text :
                    string.IsNullOrWhiteSpace(_outputPath.Text) ? "" : Path.Combine(_outputPath.Text, "collect-report.json");
                AddOptionalArgument(start, "--report", report_path);
            }
            else
                AddOptionalArgument(start, "--output", _outputPath.Text);
            if (_command.Text == "build" && !_buildPlayer.Checked)
                start.ArgumentList.Add("--no-build-player");
            if (_command.Text == "build" && _rebuildAssets.Checked)
                start.ArgumentList.Add("--rebuild-assets");
            if (_command.Text == "build" && _clean.Checked)
                start.ArgumentList.Add("--clean");
        }
        _cancel_requested = false;
        _run_after_build = _command.Text == "build" && _runAfterBuild.Checked;
        _log.Clear();
        _progress.Value = 0;
        _published_package_path = "";
        _status.Text = "Starting...";
        _runButton.Enabled = false;
        _cancelButton.Enabled = true;
        try
        {
            using var process = new Process { StartInfo = start, EnableRaisingEvents = true };
            _process = process;
            process.Start();
            var stdout = ReadOutputAsync(process.StandardOutput);
            var stderr = ReadOutputAsync(process.StandardError);
            await Task.WhenAll(stdout, stderr, process.WaitForExitAsync());
            _status.Text = _cancel_requested ? $"Canceled (process terminated, exit {process.ExitCode})" :
                process.ExitCode == 0 ? "Completed" : $"Failed (exit {process.ExitCode})";
            if (!_cancel_requested && process.ExitCode == 0 && _run_after_build)
                await LaunchPlayerAsync();
        }
        catch (Exception error)
        {
            AppendLog(error.ToString());
            _status.Text = "Failed to start";
        }
        finally
        {
            _process = null;
            _runButton.Enabled = true;
            _cancelButton.Enabled = false;
            if (_close_after_cancel) { _close_after_cancel = false; Close(); }
        }
    }

    private async Task ReadOutputAsync(StreamReader reader)
    {
        while (await reader.ReadLineAsync() is { } line)
        {
            if (line == "File content cleared and closed.")
                continue;
            if (line.StartsWith("AILUBUILD_EVENT:", StringComparison.Ordinal))
                HandleEvent(line["AILUBUILD_EVENT:".Length..]);
            else
                AppendLog(line);
        }
    }

    private static void AddOptionalArgument(ProcessStartInfo start, string name, string value)
    {
        if (!string.IsNullOrWhiteSpace(value))
        {
            start.ArgumentList.Add(name);
            start.ArgumentList.Add(value.Trim());
        }
    }

    private void HandleEvent(string json)
    {
        try
        {
            using var document = JsonDocument.Parse(json);
            var root = document.RootElement;
            var kind = root.TryGetProperty("kind", out var kind_node) ? kind_node.GetString() : "";
            if (kind == "progress")
            {
                var stage = root.GetProperty("stage").GetString() ?? "Build";
                var completed = root.GetProperty("completed").GetUInt64();
                var total = root.GetProperty("total").GetUInt64();
                var message = root.TryGetProperty("message", out var message_node) ? message_node.GetString() : null;
                var asset_guid = root.TryGetProperty("assetGuid", out var guid_node) ? guid_node.GetString() : null;
                var progress_line = total == 0
                    ? $"[{stage}] {message}"
                    : $"[{stage}] {completed}/{total} {message}";
                if (!string.IsNullOrWhiteSpace(asset_guid))
                    progress_line += $" (asset {asset_guid})";
                AppendLog(progress_line);
                BeginInvoke(new Action(() =>
                {
                    _status.Text = total == 0 ? stage : $"{stage}: {completed}/{total}";
                    _progress.Style = total == 0 ? ProgressBarStyle.Marquee : ProgressBarStyle.Continuous;
                    _progress.Value = total == 0 ? 0 : (int)Math.Min(100UL, completed * 100UL / total);
                }));
            }
            else if (kind == "diagnostic")
            {
                var source = root.TryGetProperty("source", out var source_node) ? source_node.GetString() : null;
                var diagnostic = $"{root.GetProperty("severity").GetString()} {root.GetProperty("code").GetString()}: {root.GetProperty("message").GetString()}";
                if (!string.IsNullOrWhiteSpace(source))
                    diagnostic += $" [{source}]";
                AppendLog(diagnostic);
            }
            else if (kind == "finished")
            {
                var succeeded = root.GetProperty("success").GetBoolean();
                var report_path = root.TryGetProperty("report", out var report_node) ? report_node.GetString() ?? "" : "";
                AppendLog($"Finished: success={succeeded}, exitCode={root.GetProperty("exitCode").GetInt32()}");
                if (!string.IsNullOrWhiteSpace(report_path))
                {
                    AppendLog($"Report: {report_path}");
                    _published_package_path = ReadBuildReport(report_path);
                }
            }
        }
        catch (Exception error) when (error is JsonException or InvalidOperationException or KeyNotFoundException)
        {
            AppendLog($"Invalid AiluBuild event: {error.Message}");
        }
    }

    private async Task LaunchPlayerAsync()
    {
        var prepared_run = "";
        var package_path = string.IsNullOrWhiteSpace(_published_package_path) ? _outputPath.Text : _published_package_path;
        var player = Path.Combine(package_path, "Player.exe");
        if (!File.Exists(player))
        {
            AppendLog($"Player executable not found: {player}");
            return;
        }
        try
        {
            if (!_private_run.Checked)
            {
                Process.Start(new ProcessStartInfo(player) { UseShellExecute = true, WorkingDirectory = package_path });
                return;
            }
            var saved = GetProjectDirectory(_projectPath.Text, "_saved_directory", "Saved");
            using var cancellation = new CancellationTokenSource();
            _run_copy_cancel = cancellation;
            _status.Text = "Preparing private run copy...";
            var run = await Task.Run(() => Ailu.ReleaseTools.RunCopies.Prepare(package_path, Path.Combine(saved, "BuildRuns"), cancellation.Token));
            prepared_run = run;
            cancellation.Token.ThrowIfCancellationRequested();
            var run_player = Path.Combine(run, Path.GetFileName(player));
            AppendLog($"Player run copy: {run_player}; cwd={run}; userDataRoot={Path.Combine(run, "UserData")}");
            Process.Start(new ProcessStartInfo(run_player) { UseShellExecute = false, WorkingDirectory = run });
            _status.Text = "Player launched from private copy";
        }
        catch (OperationCanceledException)
        {
            _cancel_requested = true;
            _status.Text = "Private run copy canceled";
            if (prepared_run.Length > 0) AppendLog($"Completed run copy retained without launching: {prepared_run}");
        }
        catch (Exception error)
        {
            AppendLog($"Could not launch Player: {error.Message}");
        }
        finally { _run_copy_cancel = null; }
    }

    private void CancelProcess()
    {
        if (_run_copy_cancel is not null) { _run_copy_cancel.Cancel(); _run_after_build = false; return; }
        try
        {
            if (_process is { HasExited: false })
            {
                _run_after_build = false;
                _process.Kill(entireProcessTree: true);
                _cancel_requested = true;
            }
        }
        catch (InvalidOperationException)
        {
        }
        catch (System.ComponentModel.Win32Exception error)
        {
            AppendLog($"Could not stop AiluBuild: {error.Message}");
        }
    }

    private void OpenOutputFolder()
    {
        var path = string.IsNullOrWhiteSpace(_published_package_path) ? _outputPath.Text : _published_package_path;
        if (string.IsNullOrWhiteSpace(path))
        {
            MessageBox.Show(this, "No output directory is selected or available in the build report.", "AiluBuild",
                MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        try
        {
            path = Path.GetFullPath(path);
            if (!Directory.Exists(path))
            {
                MessageBox.Show(this, $"Output directory does not exist yet:\n{path}", "AiluBuild",
                    MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            Process.Start(new ProcessStartInfo { FileName = path, UseShellExecute = true });
        }
        catch (Exception error)
        {
            AppendLog($"Could not open output directory '{path}': {error.Message}");
        }
    }

    private string ReadBuildReport(string report_path)
    {
        try
        {
            using var report = JsonDocument.Parse(File.ReadAllText(report_path));
            var root = report.RootElement;
            AppendReportField(root, "Project", "project");
            AppendReportField(root, "Profile", "profile");
            AppendReportField(root, "Build ID", "buildId");
            AppendReportField(root, "Assets", "assetCount");
            AppendReportField(root, "Cooked", "cookedCount");
            AppendReportField(root, "Cache hits", "cacheHitCount");
            AppendReportField(root, "Graph report", "graphReport");
            AppendReportField(root, "Dependency report", "dependencyReport");
            if (root.TryGetProperty("stages", out var stages) && stages.ValueKind == JsonValueKind.Array)
            {
                foreach (var stage in stages.EnumerateArray())
                {
                    var name = stage.TryGetProperty("name", out var name_node) ? name_node.GetString() : "Stage";
                    var success = stage.TryGetProperty("success", out var success_node) && success_node.GetBoolean();
                    var completed = stage.TryGetProperty("completed", out var completed_node) ? completed_node.GetUInt64() : 0;
                    var total = stage.TryGetProperty("total", out var total_node) ? total_node.GetUInt64() : 0;
                    var message = stage.TryGetProperty("message", out var message_node) ? message_node.GetString() : "";
                    AppendLog($"Stage {name}: {(success ? "success" : "failed")} ({completed}/{total}) {message}");
                }
            }
            return root.TryGetProperty("package", out var package) ? package.GetString() ?? "" : "";
        }
        catch (Exception error) when (error is IOException or JsonException or UnauthorizedAccessException)
        {
            AppendLog($"Could not read build report '{report_path}': {error.Message}");
            return "";
        }
    }

    private void ShowReportHistory()
    {
        using var picker = new OpenFileDialog { Filter = "S6 report summary/comparison (*.json)|*.json", CheckFileExists = true };
        if (picker.ShowDialog(this) != DialogResult.OK) return;
        try
        {
            var report = Ailu.ReleaseTools.BuildReports.ReadObject(picker.FileName);
            var kind = report["kind"]?.GetValue<string>();
            if (report["schema"]?.GetValue<int>() != 1 || kind is not ("ailu.release.summary" or "ailu.release.comparison"))
                throw new InvalidDataException("Select a ReleaseTools summary/comparison schema 1 file.");
            using var viewer = new Form { Text = "AiluBuild Report History", Size = new Size(900, 650), StartPosition = FormStartPosition.CenterParent };
            viewer.Controls.Add(new TextBox { Multiline = true, ReadOnly = true, Dock = DockStyle.Fill, ScrollBars = ScrollBars.Both,
                WordWrap = false, Text = "null = unavailable; logical asset bytes and physical package bytes are separate.\r\n\r\n" +
                    report.ToJsonString(new JsonSerializerOptions { WriteIndented = true }) });
            viewer.ShowDialog(this);
        }
        catch (Exception error) when (error is IOException or InvalidDataException or JsonException or InvalidOperationException or UnauthorizedAccessException)
        {
            AppendLog($"Could not open report history: {error.Message}");
        }
    }

    private void AppendReportField(JsonElement report, string label, string property_name)
    {
        if (report.TryGetProperty(property_name, out var property) && property.ValueKind != JsonValueKind.Null &&
            property.ToString() is { Length: > 0 } value)
            AppendLog($"{label}: {value}");
    }

    private void AppendLog(string line)
    {
        if (IsDisposed)
            return;
        if (InvokeRequired)
        {
            BeginInvoke(new Action(() => AppendLog(line)));
            return;
        }
        _log.AppendText(line + Environment.NewLine);
    }

    private static string FindDefaultBuildTool()
    {
        var candidates = new[]
        {
            Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "out", "test", "bin", "x64", "debug", "AiluBuild.exe")),
            Path.Combine(AppContext.BaseDirectory, "AiluBuild.exe"),
            Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "..", "..", "..", "..", ".artifacts", "out", "test", "bin", "x64", "debug", "AiluBuild.exe")),
            Path.Combine(Environment.CurrentDirectory, ".artifacts", "out", "test", "bin", "x64", "debug", "AiluBuild.exe")
        };
        return candidates.FirstOrDefault(File.Exists) ?? "";
    }
}
