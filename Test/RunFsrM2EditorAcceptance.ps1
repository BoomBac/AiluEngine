param(
    [Parameter(Mandatory)][string]$EditorExecutable,
    [Parameter(Mandatory)][string]$SceneFixtureRoot,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$DriverFile = 'FsrDepthEditorAcceptance.mjs',
    [ValidateSet('None', 'PIX', 'RenderDoc')][string]$CaptureBackend = 'None',
    [ValidateSet('Normal', 'MissingRuntime', 'DispatchFailure', 'TaaBaseline', 'MissingLoader', 'MissingUpscaler', 'RuntimeDisabled', 'NoProvider', 'CreateFailure')][string]$Scenario = 'Normal',
    [switch]$GpuValidation,
    [switch]$ThreadedRendering,
    [switch]$LinkRuntimeDlls,
    [ValidateSet('Normal', 'AlphaTest', 'NoDepthOnly', 'NoDepthOnlyConservative', 'NoDepthOnlyLinear', 'WaterGrass')][string]$MaterialFixture = 'Normal'
)
$ErrorActionPreference = 'Stop'
$repo_path = Split-Path -Parent $PSScriptRoot
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_path.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Use the F: test artifact root.' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh output directory.' }
$editor_path = (Resolve-Path -LiteralPath $EditorExecutable).Path
$fixture_path = (Resolve-Path -LiteralPath $SceneFixtureRoot).Path
$runtime_path = Join-Path $output_path 'runtime'
$project_path = Join-Path $output_path 'project'
New-Item -ItemType Directory -Path $runtime_path, $project_path | Out-Null
Copy-Item -LiteralPath $editor_path -Destination (Join-Path $runtime_path 'Editor.exe')
# Only sealed, immutable DLLs on the artifact volume may share storage; caches/configuration stay private.
$package_path = Split-Path -Parent $editor_path
$sealed_package = $LinkRuntimeDlls -or $package_path -eq 'F:\AiluEngine\TestArtifacts\fsr_m2_acceptance_20261104\sealed-runtime-final'
function CopyRuntimeDll([string]$source, [string]$destination) {
    if ($sealed_package) { New-Item -ItemType HardLink -Path $destination -Target $source | Out-Null }
    else { Copy-Item -LiteralPath $source -Destination $destination }
}
Get-ChildItem -LiteralPath $package_path -File -Filter '*.dll' | ForEach-Object {
    CopyRuntimeDll $_.FullName (Join-Path $runtime_path $_.Name)
}
# Shader/PSO caches are generated privately; no unrelated historical cache is seeded into a fresh acceptance run.
foreach ($name in @('FSR', 'Streamline')) {
    if ($name -eq 'FSR' -and $Scenario -eq 'MissingRuntime') { continue }
    $source_path = Join-Path $package_path $name
    if (-not (Test-Path -LiteralPath $source_path)) { continue }
    $destination_root = Join-Path $runtime_path $name
    New-Item -ItemType Directory -Path $destination_root | Out-Null
    foreach ($item in (Get-ChildItem -LiteralPath $source_path -Recurse)) {
        $destination = Join-Path $destination_root ([IO.Path]::GetRelativePath($source_path, $item.FullName))
        if ($item.PSIsContainer) { New-Item -ItemType Directory -Path $destination -Force | Out-Null }
        elseif ($item.Extension -eq '.dll') { CopyRuntimeDll $item.FullName $destination }
        else { Copy-Item -LiteralPath $item.FullName -Destination $destination }
    }
}
if ($Scenario -in @('MissingLoader', 'MissingUpscaler')) {
    $dll = if ($Scenario -eq 'MissingLoader') { 'amd_fidelityfx_loader_dx12.dll' } else { 'amd_fidelityfx_upscaler_dx12.dll' }
    Remove-Item -LiteralPath (Join-Path $runtime_path ('FSR/' + $dll))
}
foreach ($name in @('Assets', 'Library')) {
    Copy-Item -LiteralPath (Join-Path $fixture_path $name) -Destination $project_path -Recurse
}
New-Item -ItemType Directory -Path (Join-Path $project_path 'Engine') | Out-Null
Copy-Item -LiteralPath (Join-Path $repo_path 'Engine\Res') -Destination (Join-Path $project_path 'Engine') -Recurse
New-Item -ItemType Directory -Path (Join-Path $project_path 'Engine\Inc\Render') | Out-Null
Copy-Item -LiteralPath (Join-Path $repo_path 'Engine\Inc\Render\ShaderInterop.h') -Destination (Join-Path $project_path 'Engine\Inc\Render')
if ($MaterialFixture -ne 'Normal') {
    if ($MaterialFixture -eq 'WaterGrass') {
        & py -B (Join-Path $PSScriptRoot 'PrepareFsrM3Fixture.py') WaterGrass $fixture_path $project_path
    } else { & py -B (Join-Path $PSScriptRoot 'PrepareFsrM2MaterialFixture.py') $project_path $MaterialFixture }
    if ($LASTEXITCODE -ne 0) { throw 'Material fixture preparation failed.' }
}
foreach ($name in @('dxcompiler.dll', 'dxil.dll')) {
    $source_path = Join-Path $repo_path ('Engine\Ext\Packages\dxc\bin\x64\' + $name)
    $destination = Join-Path $runtime_path $name
    if ((Test-Path -LiteralPath $destination) -and (Get-FileHash -LiteralPath $destination).Hash -eq (Get-FileHash -LiteralPath $source_path).Hash) { continue }
    # Unlink a prior package DLL before replacing it, so the sealed source can never be overwritten through a hard link.
    if (Test-Path -LiteralPath $destination) { Remove-Item -LiteralPath $destination }
    Copy-Item -LiteralPath $source_path -Destination $destination
}
$scene_uri = 'project://Scenes/Baseline3D.almap'
$fixture_scene_path = Join-Path $project_path 'Assets\Scenes\Baseline3D.almap'
$fixture_scene = Get-Content -LiteralPath $fixture_scene_path -Raw | ConvertFrom-Json
$fixture_cameras = @($fixture_scene._entities | Where-Object { $_.PSObject.Properties.Name -contains '_camera_component' })
if ($fixture_cameras.Count -ne 1) { throw 'The baseline fixture must have exactly one explicit Main Camera.' }
$fixture_cameras[0]._tag_component._tag = 'MainCamera'
$fixture_scene | ConvertTo-Json -Depth 100 | Set-Content -LiteralPath $fixture_scene_path -Encoding utf8
@{EntityGuid=$fixture_cameras[0]._entity_guid; Tag='MainCamera'; Source='runner-owned clone only'} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $output_path 'main-camera-fixture.json') -Encoding utf8
$project_config = Get-Content -LiteralPath (Join-Path $fixture_path 'RhiValidation.ailuproject') -Raw | ConvertFrom-Json
$project_config | Add-Member -NotePropertyName '_startup_scene' -NotePropertyValue $scene_uri -Force
$project_file = Join-Path $project_path 'FsrAcceptance.ailuproject'
$project_config | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $project_file -Encoding utf8
$engine_config = Get-Content -LiteralPath (Join-Path $repo_path 'Editor\EngineConfig.json') -Raw | ConvertFrom-Json
$engine_config.isMultiThreadRender = [bool]$ThreadedRendering
$engine_config.enable_graphics_job = [bool]$ThreadedRendering
$engine_config._enable_d3d12_debug_layer = $true
$engine_config._enable_rdc = $CaptureBackend -eq 'RenderDoc'
$engine_config._enable_pix = $CaptureBackend -eq 'PIX'
$engine_config | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath (Join-Path $runtime_path 'EngineConfig.json') -Encoding utf8
$editor_config = Get-Content -LiteralPath (Join-Path $repo_path 'Editor\EditorConfig.json') -Raw | ConvertFrom-Json
$editor_config._window_size = @(1280, 720)
$editor_config._scene_path = $scene_uri
$editor_config | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath (Join-Path $runtime_path 'EditorConfig.json') -Encoding utf8
Copy-Item -LiteralPath (Join-Path $repo_path 'Editor\dock_layout.json') -Destination $runtime_path
$editor_process = $null
$driver_process = $null
$exit_code = -1
$forced_termination = $false
$close_requested = $false
$environment_names = @('AILU_D3D12_VALIDATION_REPORT', 'AILU_D3D12_GBV', 'AILU_FSR_INJECT_DISPATCH_FAILURE', 'AILU_FSR_DISPATCH_DIAGNOSTICS',
    'AILU_ACCEPTANCE_RPC_TIMEOUT_MS', 'AILU_ACCEPTANCE_CAPTURE_TIMEOUT_MS', 'AILU_FSR_DISABLE', 'AILU_FSR_INJECT_NO_PROVIDER', 'AILU_FSR_INJECT_CREATE_FAILURE')
$original_environment = @{}
foreach ($name in $environment_names) { $original_environment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process') }
@{Scenario=$Scenario; GpuValidation=[bool]$GpuValidation; CaptureBackend=$CaptureBackend; MaterialFixture=$MaterialFixture; CacheSeeding=$false; ThreadedRendering=[bool]$ThreadedRendering} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $output_path 'acceptance-options.json') -Encoding utf8
$protected_files = @('Editor\EngineConfig.json', 'Editor\EditorConfig.json', 'Editor\dock_layout.json',
    'Engine\Res\Materials\StandardPBR.alasset', 'FileAppender_log.txt', 'imgui.ini', 'render_graph.dot', 'render_graph_timeline.dot',
    'Editor\Res\UI\main_widget.json')
$backups = @()
$backup_root = Join-Path $output_path 'backups'
New-Item -ItemType Directory -Path $backup_root | Out-Null
foreach ($relative in $protected_files) {
    $source_path = Join-Path $repo_path $relative
    $existed = Test-Path -LiteralPath $source_path
    $backup_path = Join-Path $backup_root ($backups.Count.ToString() + '.bin')
    $original_hash = $null
    if ($existed) {
        Copy-Item -LiteralPath $source_path -Destination $backup_path
        $original_hash = (Get-FileHash -LiteralPath $source_path).Hash
    }
    $backups += @{Path=$source_path; Backup=$backup_path; Existed=$existed; Hash=$original_hash}
}
$backups | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $output_path 'workspace-backups.json') -Encoding utf8
. (Join-Path $PSScriptRoot 'RhiEditorCaptureDriver.ps1')
try {
    foreach ($name in $environment_names) { [Environment]::SetEnvironmentVariable($name, $null, 'Process') }
    if ($CaptureBackend -eq 'None') { $env:AILU_D3D12_VALIDATION_REPORT = Join-Path $output_path 'native-validation.json' }
    if ($GpuValidation) { $env:AILU_D3D12_GBV = '1' }
    if ($Scenario -eq 'DispatchFailure') { $env:AILU_FSR_INJECT_DISPATCH_FAILURE = '1' }
    if ($Scenario -eq 'RuntimeDisabled') { $env:AILU_FSR_DISABLE = '1' }
    if ($Scenario -eq 'NoProvider') { $env:AILU_FSR_INJECT_NO_PROVIDER = '1' }
    if ($Scenario -eq 'CreateFailure') { $env:AILU_FSR_INJECT_CREATE_FAILURE = '1' }
    $env:AILU_FSR_DISPATCH_DIAGNOSTICS = '1'
    $env:AILU_ACCEPTANCE_RPC_TIMEOUT_MS = '60000'
    $env:AILU_ACCEPTANCE_CAPTURE_TIMEOUT_MS = '240000'
    $arguments = @(('"' + $project_file + '"'), '--scene', $scene_uri, '--engine-res-root',
        ('"' + (Join-Path $project_path 'Engine\Res') + '"'))
    $editor_process = Start-Process -FilePath (Join-Path $runtime_path 'Editor.exe') -ArgumentList $arguments -WorkingDirectory $output_path `
        -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $output_path 'stdout.log') -RedirectStandardError (Join-Path $output_path 'stderr.log')
    $null = $editor_process.Handle
    $deadline = [DateTime]::UtcNow.AddSeconds(180)
    $session_path = Join-Path $project_path '.ailu\editor_session.json'
    while (-not (Test-Path -LiteralPath $session_path)) {
        if ($editor_process.HasExited -or [DateTime]::UtcNow -gt $deadline) { throw 'Editor initialization failed/timed out.' }
        Start-Sleep -Milliseconds 250
    }
    $session = Get-Content -LiteralPath $session_path -Raw | ConvertFrom-Json
    if ($session.pid -ne $editor_process.Id) { throw 'Automation session belongs to another process.' }
    $driver_root = Join-Path $output_path 'driver'
    New-Item -ItemType Directory -Path $driver_root | Out-Null
    foreach ($name in @($DriverFile, 'TaaEditorAcceptanceClient.mjs', 'TaaM8WindowControl.ps1')) {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination $driver_root
    }
    Get-ChildItem -LiteralPath $driver_root -File | Get-FileHash | Select-Object Path,Hash |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $output_path 'driver-hashes.json') -Encoding utf8
    $driver_arguments = @(('"' + (Join-Path $driver_root $DriverFile) + '"'), ('"' + $project_path + '"'), ('"' + $output_path + '"'))
    $driver_process = Start-Process -FilePath (Get-Command node).Source -ArgumentList $driver_arguments -WorkingDirectory $output_path `
        -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $output_path 'driver.log') -RedirectStandardError (Join-Path $output_path 'driver-error.log')
    $null = $driver_process.Handle
    $deadline = [DateTime]::UtcNow.AddSeconds(900)
    while (-not $driver_process.WaitForExit(250)) {
        if ($editor_process.HasExited -or [DateTime]::UtcNow -gt $deadline) { throw 'Editor/driver exited or acceptance timed out.' }
    }
    $exit_code = $driver_process.ExitCode
} finally {
    foreach ($name in $environment_names) { [Environment]::SetEnvironmentVariable($name, $original_environment[$name], 'Process') }
    if ($driver_process -and -not $driver_process.HasExited) { Stop-Process -Id $driver_process.Id; $driver_process.WaitForExit() }
    if ($editor_process -and -not $editor_process.HasExited) {
        $close_requested = $editor_process.CloseMainWindow()
        if (-not $close_requested) {
            $window = [RhiGpuCaptureDriver]::FindWindow([uint32]$editor_process.Id)
            $close_requested = [RhiGpuCaptureDriver]::RequestClose($window, [uint32]$editor_process.Id)
        }
        if (-not $close_requested -or -not $editor_process.WaitForExit(30000)) {
            $forced_termination = $true
            Stop-Process -Id $editor_process.Id
            $editor_process.WaitForExit()
        }
    }
    $binaries = Get-ChildItem -LiteralPath $runtime_path -File | Where-Object { $_.Name -in @('Editor.exe', 'Engine_d.dll') } |
        ForEach-Object { @{Name=$_.Name; SHA256=(Get-FileHash -LiteralPath $_.FullName).Hash} }
    @{DriverExitCode=$exit_code; Driver=$DriverFile; Binaries=$binaries; Project=$project_file; EditorExitCode=$editor_process.ExitCode;
        CloseRequested=$close_requested; ForcedTermination=$forced_termination} |
        ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $output_path 'run-summary.json') -Encoding utf8
    $integrity = foreach ($entry in $backups) {
        $current_hash = if (Test-Path -LiteralPath $entry.Path) { (Get-FileHash -LiteralPath $entry.Path).Hash } else { $null }
        $changed = $current_hash -ne $entry.Hash
        if ($changed) {
            if ($entry.Existed) { Copy-Item -LiteralPath $entry.Backup -Destination $entry.Path -Force }
            elseif (Test-Path -LiteralPath $entry.Path) { Remove-Item -LiteralPath $entry.Path -Force }
        }
        $restored = if ($entry.Existed) { (Get-FileHash -LiteralPath $entry.Path).Hash -eq $entry.Hash }
            else { -not (Test-Path -LiteralPath $entry.Path) }
        @{Path=$entry.Path; ChangedDuringRun=$changed; Restored=$restored}
    }
    $integrity | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $output_path 'workspace-integrity.json') -Encoding utf8
}
Get-Content -LiteralPath (Join-Path $output_path 'driver.log') -Tail 12
if ($exit_code -ne 0) { throw "FSR acceptance driver failed: $exit_code" }
if ($integrity.Restored -contains $false) { throw 'Workspace restoration failed.' }
