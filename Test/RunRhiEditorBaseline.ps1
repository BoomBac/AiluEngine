param(
    [Parameter(Mandatory)][string]$EditorExecutable,
    [Parameter(Mandatory)][string]$SceneFixtureRoot,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateSet('EmptyEditor', 'Baseline3D')][string]$Scene = 'EmptyEditor',
    [ValidateRange(1, 10000)][int]$Warmup = 120,
    [ValidateRange(1, 10000)][int]$Samples = 120,
    [switch]$NoStatistics,
    [switch]$FrameWall,
    [ValidateRange(1,3600)][int]$TimeoutSeconds = 600,
    [string]$ArtifactRoot = 'F:\AiluEngine\TestArtifacts'
)
$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSVersion.Major -lt 7) { throw 'Use PowerShell 7 (pwsh); Windows PowerShell UTF8 BOM is incompatible with this fixture.' }
$repo_path = Split-Path -Parent $PSScriptRoot
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
$artifact_root = [IO.Path]::GetFullPath($ArtifactRoot).TrimEnd('\','/') + [IO.Path]::DirectorySeparatorChar
if (-not $output_path.StartsWith($artifact_root, [StringComparison]::OrdinalIgnoreCase)) { throw 'Use the configured ArtifactRoot.' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh output directory.' }
$editor_path = (Resolve-Path -LiteralPath $EditorExecutable).Path
$fixture_path = (Resolve-Path -LiteralPath $SceneFixtureRoot).Path
$runtime = Join-Path $output_path 'runtime'
$project = Join-Path $output_path 'project'
New-Item -ItemType Directory -Path $runtime, $project | Out-Null
Copy-Item -LiteralPath $editor_path -Destination (Join-Path $runtime 'Editor.exe')
Get-ChildItem -LiteralPath (Split-Path -Parent $editor_path) -File -Filter '*.dll' | Copy-Item -Destination $runtime
$shader_cache_seed = Join-Path (Split-Path -Parent $editor_path) 'cache'
if (Test-Path -LiteralPath $shader_cache_seed) { Copy-Item -LiteralPath $shader_cache_seed -Destination (Join-Path $runtime 'cache') -Recurse }
foreach ($name in @('Assets', 'Library', 'Engine')) {
    $source = Join-Path $fixture_path $name
    if (Test-Path -LiteralPath $source) { Copy-Item -LiteralPath $source -Destination (Join-Path $project $name) -Recurse }
}
foreach ($dependency in @('dxcompiler.dll','dxil.dll')) {
    Copy-Item -LiteralPath (Join-Path $repo_path ('Engine\Ext\Packages\dxc\bin\x64\' + $dependency)) -Destination $runtime -Force
}
$fbx_mode = if ($FrameWall) {'release'} else {'debug'}
$fbx_source = Join-Path $repo_path ('Engine\Ext\Packages\fbxsdk\lib\vs2019\x64\' + $fbx_mode + '\libfbxsdk.dll')
Copy-Item -LiteralPath $fbx_source -Destination (Join-Path $runtime 'libfbxsdk.dll') -Force
$scene_uri = 'project://Scenes/' + $Scene + '.almap'
$project_config = Get-Content -LiteralPath (Join-Path $fixture_path 'RhiValidation.ailuproject') -Raw | ConvertFrom-Json
$project_config | Add-Member -NotePropertyName '_startup_scene' -NotePropertyValue $scene_uri -Force
$project_file = Join-Path $project 'Baseline.ailuproject'
$project_config | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $project_file -Encoding utf8
$engine_config = Get-Content -LiteralPath (Join-Path $repo_path 'Editor\EngineConfig.json') -Raw | ConvertFrom-Json
$engine_config.isMultiThreadRender = $false
$engine_config.enable_graphics_job = $false
$engine_config._enable_d3d12_debug_layer = -not $FrameWall
$engine_config._enable_rdc = $false
$engine_config._enable_pix = $false
$engine_config | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath (Join-Path $runtime 'EngineConfig.json') -Encoding utf8
$editor_config = Get-Content -LiteralPath (Join-Path $repo_path 'Editor\EditorConfig.json') -Raw | ConvertFrom-Json
$editor_config._window_size = @(1280, 720)
$editor_config._position = @(0.0, 3.0, -10.0)
$editor_config._rotation = @(0.0, 0.0, 0.0, 1.0)
$editor_config._controller_rot = @(0.0, 0.0)
$editor_config._scene_path = $scene_uri
$editor_config | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath (Join-Path $runtime 'EditorConfig.json') -Encoding utf8
Copy-Item -LiteralPath (Join-Path $repo_path 'Editor\dock_layout.json') -Destination (Join-Path $runtime 'dock_layout.json')
$protected_files = @('Editor\EngineConfig.json', 'Editor\EditorConfig.json', 'Editor\dock_layout.json',
    'Engine\Res\Materials\StandardPBR.alasset', 'FileAppender_log.txt', 'imgui.ini', 'render_graph.dot', 'render_graph_timeline.dot',
    'Editor\Res\UI\main_widget.json')
$backups = @()
$backup_root = Join-Path $output_path 'backups'
New-Item -ItemType Directory -Path $backup_root | Out-Null
foreach ($relative in $protected_files) {
    $path = Join-Path $repo_path $relative
    $existed = Test-Path -LiteralPath $path
    $backup = Join-Path $backup_root ($backups.Count.ToString() + '.bin')
    $original_hash = $null
    if ($existed) { Copy-Item -LiteralPath $path -Destination $backup; $original_hash = (Get-FileHash -LiteralPath $path).Hash }
    $backups += @{Path=$path; Backup=$backup; Existed=$existed; Hash=$original_hash}
}
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class RhiBaselineWindow {
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hwnd, int command);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out Rect rect);
    [DllImport("user32.dll")] private static extern bool ShowWindowAsync(IntPtr hwnd, int command);
    [StructLayout(LayoutKind.Sequential)] private struct KeyboardInput {
        public ushort _virtual_key, _scan_code; public uint _flags, _time; public UIntPtr _extra_info;
    }
    [StructLayout(LayoutKind.Explicit, Size=40)] private struct Input {
        [FieldOffset(0)] public uint _type; [FieldOffset(8)] public KeyboardInput _keyboard;
    }
    [DllImport("user32.dll", SetLastError=true)] private static extern uint SendInput(uint count, Input[] input, int size);
    [DllImport("dwmapi.dll", EntryPoint="DwmFlush")] public static extern int FlushComposition();
    public static void AuthorizeActivation() { s_input_target = IntPtr.Zero; }
    private static IntPtr s_input_target;
    public static bool Activate(IntPtr hwnd) {
        if (GetForegroundWindow() == hwnd) return true;
        ShowWindowAsync(hwnd, 9);
        SetForegroundWindow(hwnd);
        if (GetForegroundWindow() == hwnd) return true;
        if (s_input_target != hwnd) {
            // Microsoft's foreground-lock contract: ALT permits a fresh foreground request. No global setting is changed.
            s_input_target = hwnd;
            var input = new Input[2];
            input[0]._type = input[1]._type = 1;
            input[0]._keyboard._virtual_key = input[1]._keyboard._virtual_key = 0x12;
            input[1]._keyboard._flags = 2;
            uint sent = SendInput(2, input, Marshal.SizeOf<Input>());
            Console.WriteLine("Foreground ALT sent="+sent+" error="+Marshal.GetLastWin32Error());
        }
        SetForegroundWindow(hwnd);
        return GetForegroundWindow() == hwnd;
    }
    private delegate bool EnumWindowsProc(IntPtr hwnd, IntPtr parameter);
    [DllImport("user32.dll")] private static extern bool EnumWindows(EnumWindowsProc callback, IntPtr parameter);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint process);
    public static IntPtr FindProcessWindow(uint process) {
        IntPtr result = IntPtr.Zero; long largest = 0;
        EnumWindows((hwnd, parameter) => {
            uint owner; GetWindowThreadProcessId(hwnd, out owner); Rect rect;
            if (owner == process && GetWindowRect(hwnd, out rect)) {
                long area = (long)(rect.Right - rect.Left) * (rect.Bottom - rect.Top);
                if (area > largest) { largest = area; result = hwnd; }
            }
            return true;
        }, IntPtr.Zero);
        return result;
    }
}
'@
$prior_foreground = [RhiBaselineWindow]::GetForegroundWindow()
$profile_file = Join-Path $output_path $(if ($FrameWall) {'frame-wall.csv'} else {'profile.csv'})
$arguments = @(('"' + $project_file + '"'), '--scene', $scene_uri, '--engine-res-root',
    ('"' + (Join-Path $project 'Engine\Res') + '"'), $(if ($FrameWall) {'--benchmark-frame-capture'} else {'--profile-capture'}),
    $Warmup, $Samples, ('"' + $profile_file + '"'))
if (-not $FrameWall) { $arguments += '--rhi-baseline' }
if ($NoStatistics) { $arguments += '--rhi-statistics-off' }
$process = $null
$exit_code = -1
$foreground_verified = $false
$screenshot_saved = $false
$screenshot_row = 0
$screenshot_foreground_before = $false
$screenshot_foreground_after = $false
$timed_out = $false
try {
    $process = Start-Process -FilePath (Join-Path $runtime 'Editor.exe') -ArgumentList $arguments -WorkingDirectory $output_path `
        -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $output_path 'stdout.log') -RedirectStandardError (Join-Path $output_path 'stderr.log')
    $null = $process.Handle
    @{PID=$process.Id; Executable=(Join-Path $runtime 'Editor.exe'); StartTimeUtcTicks=$process.StartTime.ToUniversalTime().Ticks} |
        ConvertTo-Json | Set-Content -LiteralPath ($output_path + '.process.json') -Encoding utf8
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while (-not $process.WaitForExit(250)) {
        if ([DateTime]::UtcNow -gt $deadline) { $timed_out = $true; break }
        $process.Refresh()
        $window_handle = $process.MainWindowHandle
        if ($window_handle -eq [IntPtr]::Zero) { $window_handle = [RhiBaselineWindow]::FindProcessWindow([uint32]$process.Id) }
        if ($window_handle -ne [IntPtr]::Zero -and -not $foreground_verified) {
            $foreground_verified = [RhiBaselineWindow]::Activate($window_handle)
            ('{0:o} target={1} foreground={2} activated={3}' -f [DateTime]::UtcNow, $window_handle,
                [RhiBaselineWindow]::GetForegroundWindow(), $foreground_verified) | Add-Content -LiteralPath (Join-Path $output_path 'window-activation.log')
        }
        $metrics_path = if ($FrameWall) {$profile_file} else {Join-Path $output_path 'profile.rhi.csv'}
        if ($foreground_verified -and -not $screenshot_saved -and (Test-Path -LiteralPath $metrics_path)) {
            $metric_rows = Get-Content -LiteralPath $metrics_path -ErrorAction SilentlyContinue
            if ($metric_rows.Count -gt [Math]::Max(1, [int]($Warmup / 2)) -and $metric_rows.Count -le $Warmup) {
                if ([RhiBaselineWindow]::GetForegroundWindow() -ne $window_handle) {
                    [RhiBaselineWindow]::AuthorizeActivation()
                    [RhiBaselineWindow]::Activate($window_handle) | Out-Null
                }
                if ([RhiBaselineWindow]::GetForegroundWindow() -ne $window_handle) { continue }
                [RhiBaselineWindow]::FlushComposition() | Out-Null
                $screenshot_foreground_before = [RhiBaselineWindow]::GetForegroundWindow() -eq $window_handle
                if (-not $screenshot_foreground_before) { continue }
                $rectangle = New-Object RhiBaselineWindow+Rect
                if ([RhiBaselineWindow]::GetWindowRect($window_handle, [ref]$rectangle)) {
                    $bitmap = New-Object Drawing.Bitmap(($rectangle.Right - $rectangle.Left), ($rectangle.Bottom - $rectangle.Top))
                    $graphics = [Drawing.Graphics]::FromImage($bitmap)
                    try {
                        $graphics.CopyFromScreen($rectangle.Left, $rectangle.Top, 0, 0, $bitmap.Size)
                        $screenshot_foreground_after = [RhiBaselineWindow]::GetForegroundWindow() -eq $window_handle
                        if ($screenshot_foreground_after) {
                            $bitmap.Save((Join-Path $output_path 'editor-presented.png'), [Drawing.Imaging.ImageFormat]::Png)
                            $screenshot_saved = $true
                            $screenshot_row = $metric_rows.Count - 1
                        }
                        ('{0:o} target={1} before={2} after={3} row={4}' -f [DateTime]::UtcNow, $window_handle,
                            $screenshot_foreground_before,$screenshot_foreground_after,($metric_rows.Count-1)) |
                            Add-Content -LiteralPath (Join-Path $output_path 'screenshot-foreground.log')
                    } finally { $graphics.Dispose(); $bitmap.Dispose() }
                }
            }
        }
    }
    if (-not $timed_out) {
        $process.WaitForExit()
        $exit_code = $process.ExitCode
        if ($null -eq $exit_code) { throw 'Process exit code unavailable; cannot accept this run.' }
    }
} finally {
    if ($process -and -not $process.HasExited) { Stop-Process -Id $process.Id; $process.WaitForExit() }
    [RhiBaselineWindow]::SetForegroundWindow($prior_foreground) | Out-Null
    $integrity = foreach ($entry in $backups) {
        $current = if (Test-Path -LiteralPath $entry.Path) { (Get-FileHash -LiteralPath $entry.Path).Hash } else { $null }
        $changed = $current -ne $entry.Hash
        if ($changed) {
            if ($entry.Existed) { Copy-Item -LiteralPath $entry.Backup -Destination $entry.Path -Force }
            elseif (Test-Path -LiteralPath $entry.Path) { Remove-Item -LiteralPath $entry.Path -Force }
        }
        $restored = if ($entry.Existed) { (Get-FileHash -LiteralPath $entry.Path).Hash -eq $entry.Hash } else { -not (Test-Path -LiteralPath $entry.Path) }
        @{Path=$entry.Path; ChangedDuringRun=$changed; Restored=$restored}
    }
    $integrity | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $output_path 'workspace-integrity.json') -Encoding utf8
}
@{Case=$Scene; PID=$process.Id; ExitCode=$exit_code; TimedOut=$timed_out; ForegroundVerified=$foreground_verified; Screenshot=$screenshot_saved;
    FrameWall=[bool]$FrameWall; TimeoutSeconds=$TimeoutSeconds;
    FbxSource=$fbx_source; FbxSHA256=(Get-FileHash -LiteralPath (Join-Path $runtime 'libfbxsdk.dll')).Hash;
    ScreenshotForegroundBefore=$screenshot_foreground_before; ScreenshotForegroundAfter=$screenshot_foreground_after;
    Warmup=$Warmup; Samples=$Samples; StatisticsEnabled=(-not $FrameWall -and -not $NoStatistics); ScreenshotRow=$screenshot_row; SceneURI=$scene_uri;
    Executable=(Join-Path $runtime 'Editor.exe'); ShaderCacheSeed=$shader_cache_seed;
    ExecutableSHA256=(Get-FileHash -LiteralPath (Join-Path $runtime 'Editor.exe')).Hash;
    EngineSHA256=(Get-FileHash -LiteralPath (Join-Path $runtime $(if ($FrameWall) {'Engine.dll'} else {'Engine_d.dll'}))).Hash; Arguments=$arguments
} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $output_path 'run-summary.json') -Encoding utf8
((Join-Path $runtime 'Editor.exe') + ' ' + ($arguments -join ' ')) | Set-Content -LiteralPath (Join-Path $output_path 'command.txt') -Encoding utf8
Get-Content -LiteralPath (Join-Path $output_path 'stderr.log') -Tail 5
Write-Output "EDITOR_EXIT=$exit_code FOREGROUND=$foreground_verified SCREENSHOT=$screenshot_saved TIMED_OUT=$timed_out"
if ($integrity.Restored -contains $false) { throw 'Workspace file restoration failed.' }
if ($exit_code -ne 0 -or -not $foreground_verified -or (-not $FrameWall -and -not $screenshot_saved)) { exit 1 }
exit 0
