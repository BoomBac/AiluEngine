# Native capture transport evidence only: inspect/replay the resulting capture separately.
param(
    [Parameter(Mandatory)][string]$EditorExecutable,
    [Parameter(Mandatory)][string]$SceneFixtureRoot,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateSet('PIX', 'RenderDoc')][string]$Backend = 'PIX',
    [ValidateSet('Automation', 'F11', 'Menu')][string]$Trigger = 'Automation',
    [ValidateSet('EmptyEditor', 'Baseline3D')][string]$Scene = 'Baseline3D',
    [ValidateRange(60, 10000)][int]$Warmup = 240,
    [ValidateRange(1, 10000)][int]$Samples = 120,
    [ValidateRange(1, 1000)][int]$TriggerAfterFrames = 30,
    [ValidateRange(30, 1800)][int]$TimeoutSeconds = 600,
    [switch]$OpenCaptureUI,
    [switch]$SkipRhiProbe,
    [switch]$CaptureOnly,
    [switch]$NoWindowInput
)
if ($NoWindowInput -and $Trigger -ne 'Automation') { throw 'NoWindowInput requires the automation trigger.' }
if ($CaptureOnly -and -not $SkipRhiProbe) { throw 'CaptureOnly requires explicit SkipRhiProbe; it provides no Debug message evidence.' }
if ($Trigger -eq 'F11' -and ($Backend -ne 'PIX' -or -not $OpenCaptureUI)) {
    throw 'The real F11 shortcut supports PIX and opens its UI; explicitly use -Backend PIX -OpenCaptureUI.'
}
if ($TriggerAfterFrames -ge $Warmup) { throw 'TriggerAfterFrames must be below Warmup.' }
$ErrorActionPreference = 'Stop'
$repo_path = Split-Path -Parent $PSScriptRoot
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_path.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Use the F: test artifact root.' }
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
# Fixture scenes/assets are reused; production engine resources must match this checkout, not the old fixture's shaders.
New-Item -ItemType Directory -Path (Join-Path $project 'Engine') -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $repo_path 'Engine\Res') -Destination (Join-Path $project 'Engine') -Recurse -Force
$shader_root = Join-Path $project 'Engine\Res\Shaders'
Get-ChildItem -LiteralPath $shader_root -File -Recurse | ForEach-Object {
    @{Path=[IO.Path]::GetRelativePath($shader_root, $_.FullName); SHA256=(Get-FileHash -LiteralPath $_.FullName).Hash}
} | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $output_path 'shader-source-manifest.json') -Encoding utf8
foreach ($dependency in @('dxcompiler.dll','dxil.dll')) {
    Copy-Item -LiteralPath (Join-Path $repo_path ('Engine\Ext\Packages\dxc\bin\x64\' + $dependency)) -Destination $runtime -Force
}
$scene_uri = 'project://Scenes/' + $Scene + '.almap'
$project_config = Get-Content -LiteralPath (Join-Path $fixture_path 'RhiValidation.ailuproject') -Raw | ConvertFrom-Json
$project_config | Add-Member -NotePropertyName '_startup_scene' -NotePropertyValue $scene_uri -Force
$project_file = Join-Path $project 'Baseline.ailuproject'
$project_config | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $project_file -Encoding utf8
$engine_config = Get-Content -LiteralPath (Join-Path $repo_path 'Editor\EngineConfig.json') -Raw | ConvertFrom-Json
$engine_config.isMultiThreadRender = $false
$engine_config.enable_graphics_job = $false
$engine_config._enable_d3d12_debug_layer = $true
$engine_config._enable_rdc = $Backend -eq 'RenderDoc'
$engine_config._enable_pix = $Backend -eq 'PIX'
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
. (Join-Path $PSScriptRoot 'RhiEditorCaptureDriver.ps1')
$captures_path = Join-Path $output_path 'captures'
New-Item -ItemType Directory -Path $captures_path | Out-Null
$prior_foreground = [RhiGpuCaptureDriver]::GetForegroundWindow()
$profile_file = Join-Path $output_path 'profile.csv'
$arguments = @(('"' + $project_file + '"'), '--scene', $scene_uri, '--engine-res-root',
    ('"' + (Join-Path $project 'Engine\Res') + '"'))
if (-not $CaptureOnly) { $arguments += @('--profile-capture', $Warmup, $Samples, ('"' + $profile_file + '"')) }
if (-not $SkipRhiProbe) { $arguments += '--rhi-baseline' }
((Join-Path $runtime 'Editor.exe') + ' ' + ($arguments -join ' ')) | Set-Content -LiteralPath (Join-Path $output_path 'command.txt') -Encoding utf8
$process = $null
$exit_code = -1
$timed_out = $false
$triggered = $false
$foreground_verified = $false
$screenshot_saved = $false
$failure_reason = $null
$capture_files = @()
$capture_response = $null
$frame_count_at_trigger = 0
$request_index = 0
$close_requested = $false
$completion_verified = $false
$extension = if ($Backend -eq 'PIX') { '.wpix' } else { '.rdc' }
try {
    $process = Start-Process -FilePath (Join-Path $runtime 'Editor.exe') -ArgumentList $arguments -WorkingDirectory $output_path `
        -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $output_path 'stdout.log') -RedirectStandardError (Join-Path $output_path 'stderr.log')
    $null = $process.Handle
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while (-not $process.WaitForExit(100)) {
        if ([DateTime]::UtcNow -gt $deadline) { $timed_out = $true; throw 'Editor native capture deadline exceeded.' }
        if (-not $triggered) {
            $session_file = Join-Path $project '.ailu\editor_session.json'
            if (-not (Test-Path -LiteralPath $session_file)) { continue }
            $window = [RhiGpuCaptureDriver]::FindWindow([uint32]$process.Id)
            if ($window -eq [IntPtr]::Zero) { continue }
            $foreground_verified = -not $NoWindowInput -and [RhiGpuCaptureDriver]::Activate($window)
            @{Window=$window.ToInt64(); Foreground=[RhiGpuCaptureDriver]::GetForegroundWindow().ToInt64(); Active=$foreground_verified} |
                ConvertTo-Json | Set-Content -LiteralPath (Join-Path $output_path 'activation-latest.json') -Encoding utf8
            if (-not $NoWindowInput -and -not $foreground_verified) { continue }
            $session = Get-Content -LiteralPath $session_file -Raw | ConvertFrom-Json
            if ($session.pid -ne $process.Id) { throw 'Automation session PID does not match this isolated Editor.' }
            # Profile CSV is buffered until shutdown. Query the actual completed GPU frame instead.
            $ready_request = @{request_id=(++$request_index); method='editor.get_scene_camera'; arguments=@{};
                context=@{caller='rhi-native-capture-validation'; allow_write=$false; allow_destructive=$false}} | ConvertTo-Json -Depth 4 -Compress
            try { $ready_json = [RhiGpuCaptureDriver]::Invoke($session.pipe_name, $ready_request) }
            catch [TimeoutException] { continue }
            catch [IO.IOException] { continue }
            $ready = $ready_json | ConvertFrom-Json
            $ready_json | Set-Content -LiteralPath (Join-Path $output_path 'ready-last.json') -Encoding utf8
            if (-not $ready.success -or [int64]$ready.data.frame -lt $TriggerAfterFrames) { continue }
            $ready_json | Set-Content -LiteralPath (Join-Path $output_path 'ready-camera.json') -Encoding utf8
            $rectangle = New-Object RhiGpuCaptureDriver+Rect
            if (-not $NoWindowInput -and [RhiGpuCaptureDriver]::GetWindowRect($window, [ref]$rectangle)) {
                $bitmap = New-Object Drawing.Bitmap(($rectangle._right - $rectangle._left), ($rectangle._bottom - $rectangle._top))
                $graphics = [Drawing.Graphics]::FromImage($bitmap)
                try {
                    $graphics.CopyFromScreen($rectangle._left, $rectangle._top, 0, 0, $bitmap.Size)
                    if ([RhiGpuCaptureDriver]::GetForegroundWindow() -eq $window) {
                        $bitmap.Save((Join-Path $output_path 'editor-before-trigger.png'), [Drawing.Imaging.ImageFormat]::Png)
                        $screenshot_saved = $true
                    }
                } finally { $graphics.Dispose(); $bitmap.Dispose() }
            }
            $frame_count_at_trigger = [int64]$ready.data.frame
            if ($Trigger -eq 'Menu') {
                # Open the real menu only. An external driver must inspect the screenshot and click the real ImGui capture button.
                $menu_error = $null
                try { & (Join-Path $PSScriptRoot 'RhiCaptureMenuDriver.ps1') -ProjectRoot $project -OutputDirectory (Join-Path $output_path 'menu-open') }
                catch { $menu_error = $_.Exception.Message }
                $capture_response = @{Entry='Native Menu -> Window -> Common Debug; awaiting externally observed capture button click';
                    CaptureButtonClickVerified=$false; MenuOpenError=$menu_error; Screenshot=(Join-Path $output_path 'menu-open\after.png')}
            } elseif ($Trigger -eq 'F11') {
                $sent = [RhiGpuCaptureDriver]::TapKey(0x7a)
                $capture_response = @{Entry='EditorLayer F11 -> legacy TakePixCapture()'; SentInputCount=$sent; OpenUI=$true}
                if ($sent -ne 2) { throw 'F11 SendInput did not deliver both keyboard events.' }
            } else {
                $request = @{request_id=(++$request_index); method='render.capture_gpu'; arguments=@{backend=$Backend.ToLowerInvariant(); open_ui=[bool]$OpenCaptureUI};
                    # Existing automation permissions use allow_destructive for all external effects, including capture files.
                    context=@{caller='rhi-native-capture-validation'; allow_write=$true; allow_destructive=$true; interactive=$false}}
                $request_json = $request | ConvertTo-Json -Depth 6 -Compress
                $request_json | Set-Content -LiteralPath (Join-Path $output_path 'capture-request.json') -Encoding utf8
                $response_json = [RhiGpuCaptureDriver]::Invoke($session.pipe_name, $request_json)
                $response_json | Set-Content -LiteralPath (Join-Path $output_path 'capture-response.json') -Encoding utf8
                $capture_response = $response_json | ConvertFrom-Json
                if (-not $capture_response.success) { throw ('Capture request rejected: ' + $response_json) }
            }
            $triggered = $true
            @{Utc=[DateTime]::UtcNow.ToString('o'); PID=$process.Id; Window=$window.ToInt64(); Foreground=$foreground_verified;
                Trigger=$Trigger; Frame=$frame_count_at_trigger; Response=$capture_response} |
                ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $output_path 'trigger.json') -Encoding utf8
        }
        # EditorApp removes root *.wpix on shutdown. Preserve a completed, exclusively readable copy while it still runs.
        if ($triggered -and $capture_files.Count -eq 0) {
            $candidates = @(Get-ChildItem -LiteralPath $output_path -File -Filter ('*' + $extension))
            $rdc_directory = Join-Path $output_path 'RenderDocCapture'
            if (Test-Path -LiteralPath $rdc_directory) { $candidates += Get-ChildItem -LiteralPath $rdc_directory -File -Filter ('*' + $extension) -Recurse }
            foreach ($candidate in $candidates) {
                if ($candidate.Length -eq 0 -or ([DateTime]::UtcNow - $candidate.LastWriteTimeUtc).TotalMilliseconds -lt 500) { continue }
                $source_stream = $null
                $target_stream = $null
                $destination = Join-Path $captures_path $candidate.Name
                try {
                    $source_stream = [IO.File]::Open($candidate.FullName, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::None)
                    $target_stream = [IO.File]::Open($destination, [IO.FileMode]::Create, [IO.FileAccess]::Write, [IO.FileShare]::None)
                    $source_stream.CopyTo($target_stream)
                } catch [IO.IOException] { continue }
                finally {
                    if ($target_stream) { $target_stream.Dispose() }
                    if ($source_stream) { $source_stream.Dispose() }
                }
                $capture_files += @{Source=$candidate.FullName; Path=$destination; Bytes=(Get-Item -LiteralPath $destination).Length;
                    SHA256=(Get-FileHash -LiteralPath $destination).Hash; CopiedBeforeEditorExit=$true}
            }
        }
        if ($CaptureOnly -and $capture_files.Count -gt 0 -and -not $close_requested) {
            $completion_request = @{request_id=(++$request_index); method='editor.get_scene_camera'; arguments=@{};
                context=@{caller='rhi-native-capture-validation'; allow_write=$false; allow_destructive=$false}} | ConvertTo-Json -Depth 4 -Compress
            $completion_json = [RhiGpuCaptureDriver]::Invoke($session.pipe_name, $completion_request)
            $completion_json | Set-Content -LiteralPath (Join-Path $output_path 'completion-camera.json') -Encoding utf8
            $completion = $completion_json | ConvertFrom-Json
            $completion_verified = $completion.success -and [int64]$completion.data.frame -ge $frame_count_at_trigger
            if (-not $completion_verified) { throw 'Editor did not respond after native capture completion.' }
            $close_requested = $process.CloseMainWindow()
            if (-not $close_requested) { $close_requested = [RhiGpuCaptureDriver]::RequestClose($window, [uint32]$process.Id) }
        }
    }
    $process.WaitForExit()
    $exit_code = $process.ExitCode
    if ($null -eq $exit_code) { throw 'Editor exit code is unavailable.' }
} catch {
    $failure_reason = $_.Exception.Message
    $failure_reason | Set-Content -LiteralPath (Join-Path $output_path 'runner-error.txt') -Encoding utf8
} finally {
    if ($process -and -not $process.HasExited) { Stop-Process -Id $process.Id; $process.WaitForExit() }
    if (-not $NoWindowInput) { [RhiGpuCaptureDriver]::SetForegroundWindow($prior_foreground) | Out-Null }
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
$metrics_path = Join-Path $output_path 'profile.rhi.csv'
$metrics = if (Test-Path -LiteralPath $metrics_path) { @(Import-Csv -LiteralPath $metrics_path) } else { @() }
$validation_clean = $metrics.Count -eq ($Warmup + $Samples) -and
    @($metrics | Where-Object { $null -eq $_.validation_errors -or [int64]$_.validation_errors -ne 0 }).Count -eq 0
$observed_profile_frames = if (Test-Path -LiteralPath $profile_file) {
    @(Import-Csv -LiteralPath $profile_file | Select-Object -ExpandProperty frame_index -Unique | Sort-Object { [int64]$_ })
} else { @() }
$profile_frames = @($observed_profile_frames | Where-Object { [int64]$_ -ge $Warmup -and [int64]$_ -lt ($Warmup + $Samples) })
$profile_samples = $profile_frames.Count
if ($SkipRhiProbe) { $validation_clean = $null }
$runtime_complete = if ($SkipRhiProbe) {
    $profile_samples -eq $Samples -and [int64]$profile_frames[0] -eq $Warmup -and [int64]$profile_frames[-1] -eq ($Warmup + $Samples - 1)
} else { $validation_clean }
if ($CaptureOnly) { $runtime_complete = $completion_verified -and $close_requested -and $exit_code -eq 0 }
$log_files = @('stdout.log', 'stderr.log', 'FileAppender_log.txt') | ForEach-Object { Join-Path $output_path $_ }
$capture_messages = @($log_files | Where-Object { Test-Path -LiteralPath $_ } | ForEach-Object {
    Select-String -LiteralPath $_ -Pattern 'PIX|RenderDoc|Capture frame' | ForEach-Object { $_.Line }
})
$capture_messages | Set-Content -LiteralPath (Join-Path $output_path 'capture-messages.log') -Encoding utf8
$request_confirmed = if ($Backend -eq 'PIX') {
    @($capture_messages | Where-Object { $_ -match 'PIX capture ended:' }).Count -gt 0
} else { @($capture_messages | Where-Object { $_ -match 'RenderDoc capture requested for the next frame' }).Count -gt 0 }
$passed = $null -eq $failure_reason -and -not $timed_out -and $exit_code -eq 0 -and $triggered -and
    ($NoWindowInput -or ($foreground_verified -and $screenshot_saved)) -and $capture_files.Count -gt 0 -and $request_confirmed -and
    $runtime_complete -and -not ($integrity.Restored -contains $false)
if (-not $passed -and $null -eq $failure_reason) {
    $failure_reason = 'Incomplete native capture evidence; inspect exit, trigger, capture messages, files, validation and restoration fields.'
}
@{Result=$(if ($passed) { 'PASS_TRANSPORT_ONLY' } else { 'FAIL' }); Backend=$Backend; Trigger=$Trigger;
    MenuInteractionVerified=$false; ReplayVerified=$false; VisualAcceptanceVerified=$false; FailureReason=$failure_reason;
    ExitCode=$exit_code; TimedOut=$timed_out; Triggered=$triggered; RequestConfirmed=$request_confirmed;
    ForegroundVerified=$foreground_verified; Screenshot=$screenshot_saved; FrameCountAtTrigger=$frame_count_at_trigger;
    Captures=$capture_files; CaptureResponse=$capture_response; ExpectedFrames=($Warmup + $Samples); ActualFrames=$metrics.Count;
    ValidationClean=$validation_clean; AllProtectedFilesRestored=(-not ($integrity.Restored -contains $false));
    RhiProbeEnabled=(-not $SkipRhiProbe); CaptureOnly=[bool]$CaptureOnly; NoWindowInput=[bool]$NoWindowInput;
    RuntimeComplete=$runtime_complete; ProfileSamples=$profile_samples;
    ProfileObservedFrames=$observed_profile_frames.Count;
    ValidationStatus=$(if ($SkipRhiProbe) { 'UNAVAILABLE_PROBE_EXPLICITLY_DISABLED' } elseif ($validation_clean) { 'PASS' } else { 'FAIL' });
    Executable=(Join-Path $runtime 'Editor.exe'); Arguments=$arguments; SceneURI=$scene_uri;
    ExecutableSHA256=(Get-FileHash -LiteralPath (Join-Path $runtime 'Editor.exe')).Hash;
    EngineSHA256=(Get-FileHash -LiteralPath (Join-Path $runtime 'Engine_d.dll')).Hash
} | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $output_path 'run-summary.json') -Encoding utf8
Write-Output "CAPTURE_BACKEND=$Backend TRIGGER=$Trigger FILES=$($capture_files.Count) EXIT=$exit_code PASS=$passed"
if (-not $passed) { exit 1 }
exit 0


