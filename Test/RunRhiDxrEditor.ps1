param(
    [Parameter(Mandatory)][string]$EditorExecutable,
    [Parameter(Mandatory)][string]$SceneFixtureRoot,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$AcceptanceClient = 'RhiDxrEditorAcceptance.mjs',
    [string]$SelectionReferenceScreenshot = 'F:/AiluEngine/TestArtifacts/RHI_Rebuild/M14/2026-11-02/editor-before-02/editor-presented.png',
    [switch]$NoWindowInput
)
$ErrorActionPreference = 'Stop'
$repo_path = Split-Path -Parent $PSScriptRoot
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_path.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Use the F: test artifact root.' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh DXR output directory.' }
$editor_path = (Resolve-Path -LiteralPath $EditorExecutable).Path
$fixture_path = (Resolve-Path -LiteralPath $SceneFixtureRoot).Path
$runtime_path = Join-Path $output_path 'runtime'
$project_path = Join-Path $output_path 'project'
New-Item -ItemType Directory -Path $output_path, $runtime_path, $project_path | Out-Null
Copy-Item -LiteralPath $editor_path -Destination (Join-Path $runtime_path 'Editor.exe')
Get-ChildItem -LiteralPath (Split-Path -Parent $editor_path) -File -Filter '*.dll' | Copy-Item -Destination $runtime_path
foreach ($dependency in @('dxcompiler.dll', 'dxil.dll')) {
    Copy-Item -LiteralPath (Join-Path $repo_path ('Engine\Ext\Packages\dxc\bin\x64\' + $dependency)) -Destination $runtime_path -Force
}
foreach ($name in @('Assets', 'Library', 'Engine')) {
    Copy-Item -LiteralPath (Join-Path $fixture_path $name) -Destination (Join-Path $project_path $name) -Recurse
}
# The old baseline fixture supplies assets; production resources must come from the current checkout.
Copy-Item -LiteralPath (Join-Path $repo_path 'Engine\Res') -Destination (Join-Path $project_path 'Engine') -Recurse -Force
$project_config = Get-Content (Join-Path $fixture_path 'RhiValidation.ailuproject') -Raw | ConvertFrom-Json
$project_config | Add-Member -NotePropertyName '_startup_scene' -NotePropertyValue 'project://Scenes/Baseline3D.almap' -Force
$project_file = Join-Path $project_path 'Baseline.ailuproject'
$project_config | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $project_file -Encoding utf8
$engine_config = Get-Content (Join-Path $repo_path 'Editor\EngineConfig.json') -Raw | ConvertFrom-Json
$engine_config.isMultiThreadRender = $true
$engine_config.enable_graphics_job = $true
$engine_config._enable_d3d12_debug_layer = $true
$engine_config._enable_rdc = $false
$engine_config._enable_pix = $false
$engine_config | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath (Join-Path $runtime_path 'EngineConfig.json') -Encoding utf8
Copy-Item -LiteralPath (Join-Path $runtime_path 'EngineConfig.json') -Destination (Join-Path $output_path 'runtime-engine-config.json')
$editor_config = Get-Content (Join-Path $repo_path 'Editor\EditorConfig.json') -Raw | ConvertFrom-Json
$editor_config._scene_path = 'project://Scenes/Baseline3D.almap'
$editor_config._window_size = @(1280, 720)
$editor_config._position = @(0.0, 3.0, -10.0)
$editor_config._rotation = @(0.0, 0.0, 0.0, 1.0)
$editor_config._controller_rot = @(0.0, 0.0)
$editor_config | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath (Join-Path $runtime_path 'EditorConfig.json') -Encoding utf8
Copy-Item -LiteralPath (Join-Path $repo_path 'Editor\dock_layout.json') -Destination $runtime_path
$protected = @('Editor\EngineConfig.json', 'Editor\EditorConfig.json', 'Editor\dock_layout.json',
    'Engine\Res\Materials\StandardPBR.alasset', 'FileAppender_log.txt', 'imgui.ini', 'render_graph.dot',
    'render_graph_timeline.dot', 'Editor\Res\UI\main_widget.json') | ForEach-Object { Join-Path $repo_path $_ }
$backup_path = Join-Path $output_path 'backups'
New-Item -ItemType Directory -Path $backup_path | Out-Null
$backups = @()
foreach ($path in $protected) {
    $existed = Test-Path -LiteralPath $path
    $backup = Join-Path $backup_path ($backups.Count.ToString() + '.bin')
    $hash = $null
    if ($existed) { Copy-Item -LiteralPath $path -Destination $backup; $hash = (Get-FileHash -LiteralPath $path).Hash }
    $backups += @{Path=$path; Existed=$existed; Backup=$backup; Hash=$hash}
}
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.Diagnostics;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class RhiDxrWindow {
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int _left, _top, _right, _bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct Point { public int _x, _y; }
    [StructLayout(LayoutKind.Sequential)] private struct Message {
        public IntPtr _window; public uint _id; public UIntPtr _w_param; public IntPtr _l_param;
        public uint _time; public int _x, _y; public uint _private;
    }
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr window, int command);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr window);
    [DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll")] private static extern bool ScreenToClient(IntPtr window, ref Point point);
    [DllImport("user32.dll")] private static extern IntPtr WindowFromPoint(Point point);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out Point point);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    private delegate bool EnumWindowsProc(IntPtr window, IntPtr parameter);
    [DllImport("user32.dll")] private static extern bool EnumWindows(EnumWindowsProc callback, IntPtr parameter);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll")] private static extern bool PostMessage(IntPtr window, uint message, UIntPtr wparam, IntPtr lparam);
    public static bool RequestClose(IntPtr window, uint process) {
        uint owner; GetWindowThreadProcessId(window, out owner);
        return owner == process && PostMessage(window, 0x10, UIntPtr.Zero, IntPtr.Zero);
    }
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr window, int x, int y, int width, int height, bool repaint);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern IntPtr CreateWindowEx(
        uint extended, string class_name, string title, uint style, int x, int y, int width, int height,
        IntPtr parent, IntPtr menu, IntPtr instance, IntPtr parameter);
    [DllImport("user32.dll")] public static extern bool DestroyWindow(IntPtr window);
    [DllImport("user32.dll")] private static extern bool PeekMessage(out Message message, IntPtr window, uint first, uint last, uint remove);
    [DllImport("user32.dll")] private static extern bool TranslateMessage(ref Message message);
    [DllImport("user32.dll")] private static extern IntPtr DispatchMessage(ref Message message);
    [DllImport("kernel32.dll")] private static extern IntPtr OpenThread(uint access, bool inherit, uint id);
    [DllImport("kernel32.dll")] private static extern int GetThreadDescription(IntPtr thread, out IntPtr value);
    [DllImport("kernel32.dll")] private static extern IntPtr LocalFree(IntPtr value);
    [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr value);
    [StructLayout(LayoutKind.Sequential)] private struct KeyboardInput {
        public ushort _virtual_key, _scan_code; public uint _flags, _time; public UIntPtr _extra_info;
    }
    [StructLayout(LayoutKind.Sequential)] private struct MouseInput {
        public int _x, _y; public uint _data, _flags, _time; public UIntPtr _extra_info;
    }
    [StructLayout(LayoutKind.Explicit, Size=40)] private struct Input {
        [FieldOffset(0)] public uint _type; [FieldOffset(8)] public KeyboardInput _keyboard;
        [FieldOffset(8)] public MouseInput _mouse;
    }
    [DllImport("user32.dll", SetLastError=true)] private static extern uint SendInput(uint count, Input[] input, int size);
    private static readonly HashSet<IntPtr> s_input_targets = new HashSet<IntPtr>();
    public static bool OwnsWindow(IntPtr window, uint process) {
        uint owner; GetWindowThreadProcessId(window, out owner); return window != IntPtr.Zero && owner == process;
    }
    public static bool CanTargetPoint(IntPtr window, uint process, int x, int y) {
        if (!OwnsWindow(window, process) || GetForegroundWindow() != window || IsIconic(window)) return false;
        Rect outer, client; var point = new Point { _x = x, _y = y };
        if (!GetWindowRect(window, out outer) || outer._right - outer._left != 1280 || outer._bottom - outer._top != 720) return false;
        if (!GetClientRect(window, out client) || !ScreenToClient(window, ref point)) return false;
        return point._x >= client._left && point._x < client._right && point._y >= client._top && point._y < client._bottom &&
            OwnsWindow(WindowFromPoint(new Point { _x = x, _y = y }), process);
    }
    public static uint MoveAt(IntPtr window, uint process, int x, int y) {
        if (!CanTargetPoint(window, process, x, y) || !SetCursorPos(x, y) || !CanTargetPoint(window, process, x, y)) return 0;
        var input = new Input[1]; input[0]._mouse._flags = 0x2001;
        return SendInput(1, input, Marshal.SizeOf<Input>());
    }
    public static uint ClickAt(IntPtr window, uint process, int x, int y) {
        if (!CanTargetPoint(window, process, x, y)) return 0;
        var input = new Input[1]; input[0]._mouse._flags = 2;
        uint sent = SendInput(1, input, Marshal.SizeOf<Input>());
        System.Threading.Thread.Sleep(80);
        input[0]._mouse._flags = 4;
        return sent + SendInput(1, input, Marshal.SizeOf<Input>());
    }
    public static bool Activate(IntPtr window) {
        if (GetForegroundWindow() == window) return true;
        ShowWindow(window, 9);
        SetForegroundWindow(window);
        if (GetForegroundWindow() == window) return true;
        if (s_input_targets.Add(window)) {
            // Bounded foreground-lock handoff, matching RunRhiEditorBaseline; no global setting changes.
            var input = new Input[2];
            input[0]._type = input[1]._type = 1;
            input[0]._keyboard._virtual_key = input[1]._keyboard._virtual_key = 0x12;
            input[1]._keyboard._flags = 2;
            Console.WriteLine("Foreground ALT sent=" + SendInput(2, input, Marshal.SizeOf<Input>()) + " error=" + Marshal.GetLastWin32Error());
        }
        SetForegroundWindow(window);
        return GetForegroundWindow() == window;
    }
    public static IntPtr CreateControlWindow() {
        return CreateWindowEx(0, "STATIC", "Ailu M13 test-owned focus target", 0x10CF0000, 40, 40, 360, 120,
            IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
    }
    public static IntPtr FindProcessWindow(uint process_id) {
        IntPtr result = IntPtr.Zero; long largest = 0;
        EnumWindows((window, parameter) => {
            uint owner; GetWindowThreadProcessId(window, out owner); Rect rectangle;
            if (owner == process_id && GetWindowRect(window, out rectangle)) {
                long area = (long)(rectangle._right - rectangle._left) * (rectangle._bottom - rectangle._top);
                if (area > largest) { largest = area; result = window; }
            }
            return true;
        }, IntPtr.Zero);
        return result;
    }
    public static void Pump() {
        Message message;
        while (PeekMessage(out message, IntPtr.Zero, 0, 0, 1)) { TranslateMessage(ref message); DispatchMessage(ref message); }
    }
    public static string[] ThreadNames(int process_id) {
        var names = new List<string>();
        foreach (ProcessThread thread in Process.GetProcessById(process_id).Threads) {
            IntPtr handle = OpenThread(0x800, false, (uint)thread.Id), value = IntPtr.Zero;
            if (handle == IntPtr.Zero) continue;
            try { if (GetThreadDescription(handle, out value) >= 0) names.Add(Marshal.PtrToStringUni(value)); }
            finally { if (value != IntPtr.Zero) LocalFree(value); CloseHandle(handle); }
        }
        return names.ToArray();
    }
}
'@
$editor_process = $null
$node_process = $null
$control_window = [IntPtr]::Zero
$node_exit = -1
$editor_exit = -1
$forced_stop = $false
$thread_names = @()
$run_error = $null
$screenshot_saved = $false
$screenshot_foreground_verified = $false
$window_observations = @()
function Save-ActionScreenshot([string]$Name) {
    $bounds = New-Object RhiDxrWindow+Rect
    if (-not [RhiDxrWindow]::GetWindowRect($window_handle, [ref]$bounds) -or
        -not [RhiDxrWindow]::OwnsWindow($window_handle, [uint32]$editor_process.Id) -or
        [RhiDxrWindow]::GetForegroundWindow() -ne $window_handle) { throw 'Cannot capture the PID-owned foreground Editor.' }
    $bitmap = New-Object Drawing.Bitmap(($bounds._right - $bounds._left), ($bounds._bottom - $bounds._top))
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    try {
        $graphics.CopyFromScreen($bounds._left, $bounds._top, 0, 0, $bitmap.Size)
        if ([RhiDxrWindow]::GetForegroundWindow() -ne $window_handle) { throw 'Editor lost foreground during action screenshot.' }
        $path = Join-Path $output_path ($Name + '.png')
        $bitmap.Save($path, [Drawing.Imaging.ImageFormat]::Png)
        return $path
    } finally { $graphics.Dispose(); $bitmap.Dispose() }
}
$arguments = @(('"' + $project_file + '"'), '--scene', 'project://Scenes/Baseline3D.almap', '--engine-res-root',
    ('"' + (Join-Path $project_path 'Engine\Res') + '"'))
try {
    $editor_process = Start-Process -FilePath (Join-Path $runtime_path 'Editor.exe') -ArgumentList $arguments -WorkingDirectory $output_path `
        -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $output_path 'stdout.log') -RedirectStandardError (Join-Path $output_path 'stderr.log')
    $null = $editor_process.Handle
    $deadline = [DateTime]::UtcNow.AddSeconds(600)
    while (-not (Test-Path -LiteralPath (Join-Path $project_path '.ailu\editor_session.json'))) {
        $editor_process.Refresh()
        if ($editor_process.HasExited -or [DateTime]::UtcNow -gt $deadline) { throw 'Editor initialization failed/timed out.' }
        Start-Sleep -Milliseconds 250
    }
    $thread_names = [RhiDxrWindow]::ThreadNames($editor_process.Id)
    $thread_names | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $output_path 'thread-names.json') -Encoding utf8
    if ($thread_names -notcontains 'RenderThread') { throw 'Real render worker was not running.' }
    $editor_process.Refresh()
    $window_handle = $editor_process.MainWindowHandle
    if ($window_handle -eq [IntPtr]::Zero) { $window_handle = [RhiDxrWindow]::FindProcessWindow([uint32]$editor_process.Id) }
    if ($window_handle -eq [IntPtr]::Zero) { throw 'Editor main window unavailable.' }
    $original_rectangle = New-Object RhiDxrWindow+Rect
    if (-not [RhiDxrWindow]::GetWindowRect($window_handle, [ref]$original_rectangle)) { throw 'Cannot read Editor window bounds.' }
    $node_arguments = @(('"' + (Join-Path $PSScriptRoot $AcceptanceClient) + '"'),
        ('"' + $project_path + '"'), ('"' + $output_path + '"'))
    if ($NoWindowInput) { $node_arguments += '--no-window-input' }
    $node_process = Start-Process -FilePath (Get-Command node).Source -ArgumentList $node_arguments -WorkingDirectory $output_path `
        -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $output_path 'capture.stdout.log') -RedirectStandardError (Join-Path $output_path 'capture.stderr.log')
    $null = $node_process.Handle
    $deadline = [DateTime]::UtcNow.AddSeconds(600)
    $last_request = 0
    while (-not $node_process.WaitForExit(100)) {
        [RhiDxrWindow]::Pump()
        if ([DateTime]::UtcNow -gt $deadline) { throw 'DXR/window acceptance timed out.' }
        if ($editor_process.HasExited) { throw 'Editor exited before acceptance completed.' }
        $request_path = Join-Path $output_path 'window-request.json'
        if (-not (Test-Path -LiteralPath $request_path)) { continue }
        try { $request = Get-Content -LiteralPath $request_path -Raw | ConvertFrom-Json } catch { continue }
        if ($request.id -le $last_request) { continue }
        $last_request = $request.id
        $before = [RhiDxrWindow]::GetForegroundWindow().ToInt64()
        $minimized = $false
        $passed = $true
        $native_input = $null
        $action_error = $null
        if ($request.action -eq 'background') {
            if ($control_window -eq [IntPtr]::Zero) { $control_window = [RhiDxrWindow]::CreateControlWindow() }
            if ($control_window -eq [IntPtr]::Zero) { throw 'Cannot create test-owned focus window.' }
            [RhiDxrWindow]::ShowWindow($control_window, 5) | Out-Null
            [RhiDxrWindow]::Activate($control_window) | Out-Null
            Start-Sleep -Milliseconds 300
            [RhiDxrWindow]::Pump()
            $passed = [RhiDxrWindow]::GetForegroundWindow() -eq $control_window
        } elseif ($request.action -in @('select_mesh', 'clear_selection')) {
            $native_input = @{transport='SendInput'; target_process=$editor_process.Id; geometry_verified=$false;
                input_delivered=$false; cursor_restored=$false; sent_move=0; sent_input_count=0;
                before_screenshot=$null; after_screenshot=$null;
                reference_screenshot=$SelectionReferenceScreenshot; reference_sha256=$null}
            $prior_dpi = [IntPtr]::Zero
            $prior_cursor = New-Object RhiDxrWindow+Point
            $cursor_saved = $false
            try {
                if ($NoWindowInput) { throw 'Native selection actions require a run without -NoWindowInput.' }
                if (-not (Test-Path -LiteralPath $native_input.reference_screenshot)) { throw 'Reviewed selection screenshot unavailable.' }
                $native_input.reference_sha256 = (Get-FileHash -LiteralPath $native_input.reference_screenshot).Hash
                $prior_dpi = [RhiDxrWindow]::SetThreadDpiAwarenessContext([IntPtr](-4))
                if ($prior_dpi -eq [IntPtr]::Zero) { throw 'Cannot establish physical-pixel DPI awareness for reviewed coordinates.' }
                $cursor_saved = [RhiDxrWindow]::GetCursorPos([ref]$prior_cursor)
                if (-not $cursor_saved) { throw 'Cannot preserve the native cursor before selection input.' }
                $native_input.cursor_before = $prior_cursor
                $bounds = New-Object RhiDxrWindow+Rect
                if (-not [RhiDxrWindow]::GetWindowRect($window_handle, [ref]$bounds)) { throw 'Cannot observe selection window bounds.' }
                $native_input.before_bounds = $bounds
                if (-not [RhiDxrWindow]::OwnsWindow($window_handle, [uint32]$editor_process.Id) -or
                    ($bounds._right - $bounds._left) -ne 1280 -or ($bounds._bottom - $bounds._top) -ne 720) {
                    throw 'Reviewed selection coordinates require this PID-owned Editor at exactly 1280x720.'
                }
                [RhiDxrWindow]::Activate($window_handle) | Out-Null
                Start-Sleep -Milliseconds 300
                if ([RhiDxrWindow]::GetForegroundWindow() -ne $window_handle -or [RhiDxrWindow]::IsIconic($window_handle)) {
                    throw 'Selected Editor did not become the foreground input target.'
                }
                if (-not [RhiDxrWindow]::GetWindowRect($window_handle, [ref]$bounds)) { throw 'Activated Editor bounds unavailable.' }
                $native_input.before_bounds = $bounds
                $native_input.before_screenshot = Save-ActionScreenshot ('window-' + $request.id + '-' + $request.action + '-before')
                $relative_x = if ($request.action -eq 'select_mesh') { 140 } else { 800 }
                $relative_y = if ($request.action -eq 'select_mesh') { 227 } else { 220 }
                $screen_x = $bounds._left + $relative_x
                $screen_y = $bounds._top + $relative_y
                $native_input.relative_x = $relative_x; $native_input.relative_y = $relative_y
                $native_input.screen_x = $screen_x; $native_input.screen_y = $screen_y
                if (-not [RhiDxrWindow]::CanTargetPoint($window_handle, [uint32]$editor_process.Id, $screen_x, $screen_y)) {
                    throw 'Reviewed native input point is obscured, outside the Editor client, or no longer PID-owned.'
                }
                $native_input.geometry_verified = $true
                $native_input.sent_move = [RhiDxrWindow]::MoveAt($window_handle, [uint32]$editor_process.Id, $screen_x, $screen_y)
                if ($native_input.sent_move -ne 1) { throw 'Native selection hover was not delivered.' }
                Start-Sleep -Milliseconds 150
                $click_bounds = New-Object RhiDxrWindow+Rect
                if (-not [RhiDxrWindow]::GetWindowRect($window_handle, [ref]$click_bounds) -or
                    $click_bounds._left -ne $bounds._left -or $click_bounds._top -ne $bounds._top) {
                    throw 'Editor moved after the reviewed point was resolved; no click was sent.'
                }
                $native_input.sent_input_count = [RhiDxrWindow]::ClickAt($window_handle, [uint32]$editor_process.Id, $screen_x, $screen_y)
                if ($native_input.sent_input_count -ne 2) { throw 'Native selection click did not deliver mouse down and up.' }
                $native_input.input_delivered = $true
                Start-Sleep -Milliseconds 500
                $native_input.after_screenshot = Save-ActionScreenshot ('window-' + $request.id + '-' + $request.action + '-after')
            } catch {
                $passed = $false
                $action_error = $_.Exception.Message
                try {
                    if (-not $native_input.before_screenshot) {
                        $native_input.before_screenshot = Save-ActionScreenshot ('window-' + $request.id + '-' + $request.action + '-before-failure')
                    }
                    if (-not $native_input.after_screenshot) {
                        $native_input.after_screenshot = Save-ActionScreenshot ('window-' + $request.id + '-' + $request.action + '-after-failure')
                    }
                } catch { $native_input.diagnostic_screenshot_error = $_.Exception.Message }
            } finally {
                $after_bounds = New-Object RhiDxrWindow+Rect
                $native_input.after_bounds_observed = [RhiDxrWindow]::GetWindowRect($window_handle, [ref]$after_bounds)
                $native_input.after_bounds = $after_bounds
                $passed = $passed -and $native_input.after_bounds_observed -and
                    ($after_bounds._right - $after_bounds._left) -eq 1280 -and ($after_bounds._bottom - $after_bounds._top) -eq 720 -and
                    [RhiDxrWindow]::GetForegroundWindow() -eq $window_handle
                if ($cursor_saved) {
                    $restored_cursor = New-Object RhiDxrWindow+Point
                    $native_input.cursor_restored = [RhiDxrWindow]::SetCursorPos($prior_cursor._x, $prior_cursor._y) -and
                        [RhiDxrWindow]::GetCursorPos([ref]$restored_cursor) -and
                        $restored_cursor._x -eq $prior_cursor._x -and $restored_cursor._y -eq $prior_cursor._y
                    $native_input.cursor_after = $restored_cursor
                    if (-not $native_input.cursor_restored) { $passed = $false; $action_error = 'Native cursor restoration failed.' }
                }
                if ($prior_dpi -ne [IntPtr]::Zero) { [RhiDxrWindow]::SetThreadDpiAwarenessContext($prior_dpi) | Out-Null }
            }
        } else {
            if ($request.action -eq 'minimize_restore') {
                [RhiDxrWindow]::ShowWindow($window_handle, 6) | Out-Null
                Start-Sleep -Milliseconds 1000
                $minimized = [RhiDxrWindow]::IsIconic($window_handle)
                $passed = $minimized
            }
            [RhiDxrWindow]::ShowWindow($window_handle, 9) | Out-Null
            [RhiDxrWindow]::Activate($window_handle) | Out-Null
            if ($request.action -in @('resize', 'restore_size')) {
                $width = $original_rectangle._right - $original_rectangle._left
                $height = $original_rectangle._bottom - $original_rectangle._top
                if ($request.action -eq 'resize') { $width -= 128; $height -= 64 }
                [RhiDxrWindow]::MoveWindow($window_handle, $original_rectangle._left, $original_rectangle._top, $width, $height, $true) | Out-Null
            }
            Start-Sleep -Milliseconds 300
            $passed = $passed -and ([RhiDxrWindow]::GetForegroundWindow() -eq $window_handle) -and (-not [RhiDxrWindow]::IsIconic($window_handle))
        }
        $rectangle = New-Object RhiDxrWindow+Rect
        $has_rectangle = [RhiDxrWindow]::GetWindowRect($window_handle, [ref]$rectangle)
        if ($request.action -in @('resize', 'restore_size')) {
            $passed = $passed -and $has_rectangle -and ($rectangle._right - $rectangle._left -eq $width) -and ($rectangle._bottom - $rectangle._top -eq $height)
        }
        if ($request.action -eq 'screenshot' -and $passed -and $has_rectangle) {
            $bitmap = New-Object Drawing.Bitmap(($rectangle._right - $rectangle._left), ($rectangle._bottom - $rectangle._top))
            $graphics = [Drawing.Graphics]::FromImage($bitmap)
            try {
                $graphics.CopyFromScreen($rectangle._left, $rectangle._top, 0, 0, $bitmap.Size)
                $passed = [RhiDxrWindow]::GetForegroundWindow() -eq $window_handle
                if ($passed) {
                    $bitmap.Save((Join-Path $output_path 'editor-presented.png'), [Drawing.Imaging.ImageFormat]::Png)
                    $screenshot_saved = $true; $screenshot_foreground_verified = $true
                }
            } finally { $graphics.Dispose(); $bitmap.Dispose() }
        }
        $observation = @{id=$request.id; action=$request.action; passed=$passed; before_foreground=$before;
            after_foreground=[RhiDxrWindow]::GetForegroundWindow().ToInt64(); editor_window=$window_handle.ToInt64();
            control_window=$control_window.ToInt64(); minimized_observed=$minimized; rectangle=$rectangle; native_input=$native_input;
            error=$action_error; utc=[DateTime]::UtcNow.ToString('o')}
        $window_observations += $observation
        $window_observations | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $output_path 'window-observations.json') -Encoding utf8
        $response_path = Join-Path $output_path ('window-response-' + $request.id + '.json')
        $observation | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath ($response_path + '.tmp') -Encoding utf8
        Move-Item -LiteralPath ($response_path + '.tmp') -Destination $response_path
    }
    $node_process.Refresh()
    $node_exit = $node_process.ExitCode
    if ($node_exit -ne 0) { throw 'DXR/window acceptance client failed.' }
} catch {
    $run_error = $_.Exception.Message
} finally {
    if ($node_process -and -not $node_process.HasExited) { Stop-Process -Id $node_process.Id; $node_process.WaitForExit() }
    if ($control_window -ne [IntPtr]::Zero) { [RhiDxrWindow]::DestroyWindow($control_window) | Out-Null }
    if ($editor_process -and -not $editor_process.HasExited) {
        if (-not $editor_process.CloseMainWindow()) { [RhiDxrWindow]::RequestClose($window_handle, [uint32]$editor_process.Id) | Out-Null }
        if (-not $editor_process.WaitForExit(60000)) { $forced_stop = $true; Stop-Process -Id $editor_process.Id; $editor_process.WaitForExit() }
    }
    if ($editor_process) { $editor_process.Refresh(); $editor_exit = $editor_process.ExitCode }
    $integrity = foreach ($entry in $backups) {
        $current = if (Test-Path -LiteralPath $entry.Path) { (Get-FileHash -LiteralPath $entry.Path).Hash } else { $null }
        $changed = $current -ne $entry.Hash
        if ($changed) {
            if ($entry.Existed) { Copy-Item -LiteralPath $entry.Backup -Destination $entry.Path -Force }
            elseif (Test-Path -LiteralPath $entry.Path) { Remove-Item -LiteralPath $entry.Path }
        }
        $restored = if ($entry.Existed) { (Get-FileHash -LiteralPath $entry.Path).Hash -eq $entry.Hash } else { -not (Test-Path -LiteralPath $entry.Path) }
        @{Path=$entry.Path; Changed=$changed; Restored=$restored}
    }
    $integrity | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $output_path 'workspace-integrity.json') -Encoding utf8
    @{NodeExit=$node_exit; EditorExit=$editor_exit; ForcedStop=$forced_stop; RenderThread=($thread_names -contains 'RenderThread'); Error=$run_error;
        WindowActions=$window_observations.Count; Screenshot=$screenshot_saved; ForegroundVerified=$screenshot_foreground_verified;
        NoWindowInput=[bool]$NoWindowInput;
        EngineSHA256=(Get-FileHash (Join-Path $runtime_path 'Engine_d.dll')).Hash;
        ExecutableSHA256=(Get-FileHash (Join-Path $runtime_path 'Editor.exe')).Hash; AcceptanceClient=$AcceptanceClient; Arguments=$arguments} |
        ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $output_path 'run-summary.json') -Encoding utf8
}
if ($run_error) { Write-Output $run_error }
if ($node_exit -ne 0 -or $editor_exit -ne 0 -or $forced_stop -or (-not $NoWindowInput -and -not $screenshot_saved) -or
    $integrity.Restored -contains $false) { exit 1 }
exit 0
