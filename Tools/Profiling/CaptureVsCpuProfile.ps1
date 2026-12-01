<#
.SYNOPSIS
    Capture a bounded Visual Studio CPU Usage profile and optionally analyze it.
.EXAMPLE
    .\Tools\Profiling\CaptureVsCpuProfile.ps1 -ProcessId 1234 -OutputDirectory F:\AiluEngine\TestArtifacts\CpuRun
.EXAMPLE
    .\Tools\Profiling\CaptureVsCpuProfile.ps1 -Executable F:\AiluEngine\artifacts\out\editor\bin\x64\release\Editor.exe `
        -Arguments @('F:\Projects\Sample.ailuproject') -Visible -OutputDirectory F:\AiluEngine\TestArtifacts\EditorCpu
#>
[CmdletBinding(DefaultParameterSetName = 'Attach')]
param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [Parameter(Mandatory = $true, ParameterSetName = 'Attach')][int]$ProcessId,
    [Parameter(Mandatory = $true, ParameterSetName = 'Launch')][string]$Executable,
    [Parameter(ParameterSetName = 'Launch')][string[]]$Arguments = @(),
    [Parameter(ParameterSetName = 'Launch')][string]$WorkingDirectory,
    [int]$WarmupSeconds = 10,
    [int]$DurationSeconds = 30,
    [int]$ShutdownGraceSeconds = 10,
    [string]$Collector,
    [string]$CpuConfig,
    [string]$AnalyzerDll,
    [string]$DotNet,
    [string]$SymbolPath,
    [int]$Top = 40,
    [switch]$Visible,
    [switch]$NoAnalyze,
    [switch]$NoSystemSymbols,
    [switch]$DeepSymbols,
    [switch]$CommandLines
)

$ErrorActionPreference = 'Stop'

function Resolve-CollectorPath {
    param([string]$requested_path)
    if ($requested_path) {
        if (-not (Test-Path -LiteralPath $requested_path -PathType Leaf)) { throw "Collector not found: $requested_path" }
        return (Resolve-Path -LiteralPath $requested_path).Path
    }
    $candidates = @($requested_path, $env:AILU_VSDIAGNOSTICS,
        'E:/VS2026/Team Tools/DiagnosticsHub/Collector/VSDiagnostics.exe')
    $vswhere = 'C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $installations = & $vswhere -all -prerelease -property installationPath 2>$null
        foreach ($installation in $installations) {
            if (-not [string]::IsNullOrWhiteSpace($installation)) {
                $candidates += Join-Path $installation 'Team Tools/DiagnosticsHub/Collector/VSDiagnostics.exe'
            }
        }
    }
    foreach ($candidate in $candidates) {
        if (-not [string]::IsNullOrWhiteSpace($candidate) -and (Test-Path -LiteralPath $candidate -PathType Leaf)) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    throw 'VSDiagnostics.exe was not found. Pass -Collector or set AILU_VSDIAGNOSTICS.'
}

function Resolve-DotNetPath {
    param([string]$requested_path)
    if ($requested_path) {
        if (-not (Test-Path -LiteralPath $requested_path -PathType Leaf)) { throw "dotnet.exe not found: $requested_path" }
        return (Resolve-Path -LiteralPath $requested_path).Path
    }
    $on_path = Get-Command dotnet.exe -ErrorAction SilentlyContinue
    if ($on_path) { return $on_path.Source }
    $known_path = 'C:/Program Files/dotnet/dotnet.exe'
    if (Test-Path -LiteralPath $known_path -PathType Leaf) { return $known_path }
    throw 'dotnet.exe was not found. Pass -DotNet or install .NET 8 SDK.'
}

function Get-FileIdentity {
    param([string]$file_path)
    if (-not $file_path -or -not (Test-Path -LiteralPath $file_path -PathType Leaf)) { return $null }
    $file = Get-Item -LiteralPath $file_path
    $hash = (Get-FileHash -LiteralPath $file_path -Algorithm SHA256).Hash
    return [ordered]@{ path = $file.FullName; length = $file.Length; sha256 = $hash; last_write_utc = $file.LastWriteTimeUtc.ToString('o') }
}

function Get-SymbolInputs {
    param([string]$target_path, [string]$search_path)
    $paths = [System.Collections.Generic.List[string]]::new()
    if ($target_path) {
        $target_directory = Split-Path -Parent $target_path
        $target_pdb = Join-Path $target_directory (([System.IO.Path]::GetFileNameWithoutExtension($target_path)) + '.pdb')
        if (Test-Path -LiteralPath $target_pdb -PathType Leaf) { $paths.Add($target_pdb) }
        if (Test-Path -LiteralPath $target_directory -PathType Container) {
            foreach ($pdb in Get-ChildItem -LiteralPath $target_directory -Filter '*.pdb' -File) {
                if (-not $paths.Contains($pdb.FullName)) { $paths.Add($pdb.FullName) }
            }
        }
    }
    if ($search_path) {
        foreach ($directory in $search_path.Split(';', [System.StringSplitOptions]::RemoveEmptyEntries)) {
            if (Test-Path -LiteralPath $directory -PathType Container) {
                foreach ($pdb in Get-ChildItem -LiteralPath $directory -Filter '*.pdb' -File -ErrorAction SilentlyContinue) {
                    if (-not $paths.Contains($pdb.FullName)) { $paths.Add($pdb.FullName) }
                }
            }
        }
    }
    return @($paths | ForEach-Object { Get-FileIdentity $_ })
}

function Get-TargetInfo {
    param([System.Diagnostics.Process]$target_process, [string]$known_path, [string[]]$known_arguments)
    $target_process.Refresh()
    $target_path = $known_path
    $command_line = $null
    try {
        if (-not $target_path) { $target_path = $target_process.MainModule.FileName }
    }
    catch { }
    try {
        $command_line = (Get-CimInstance Win32_Process -Filter "ProcessId=$($target_process.Id)" -ErrorAction Stop).CommandLine
    }
    catch { }
    if (-not $command_line -and $known_arguments) { $command_line = $known_arguments -join ' | ' }
    $start_time = $null
    try { $start_time = $target_process.StartTime.ToUniversalTime().ToString('o') } catch { }
    return [ordered]@{ pid = $target_process.Id; path = $target_path; command_line = $command_line; start_time_utc = $start_time }
}

if ($WarmupSeconds -lt 0 -or $WarmupSeconds -gt 600) { throw '-WarmupSeconds must be from 0 to 600.' }
if ($DurationSeconds -lt 1 -or $DurationSeconds -gt 3600) { throw '-DurationSeconds must be from 1 to 3600.' }
if ($ShutdownGraceSeconds -lt 0 -or $ShutdownGraceSeconds -gt 120) { throw '-ShutdownGraceSeconds must be from 0 to 120.' }
if ($Top -lt 1 -or $Top -gt 500) { throw '-Top must be from 1 to 500.' }

$output_path = [System.IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_path.StartsWith('F:\AiluEngine\TestArtifacts\', [System.StringComparison]::OrdinalIgnoreCase)) {
    throw '-OutputDirectory must be under F:\AiluEngine\TestArtifacts\.'
}
if ((Test-Path -LiteralPath $output_path) -and (Get-ChildItem -LiteralPath $output_path -Force | Select-Object -First 1)) {
    throw "Output directory must be new or empty: $output_path"
}
New-Item -ItemType Directory -Force -Path $output_path | Out-Null

$collector_path = Resolve-CollectorPath $Collector
$collector_config = if ($CpuConfig) { $CpuConfig } else { Join-Path (Split-Path -Parent $collector_path) 'AgentConfigs/CpuUsageLow.json' }
if (-not (Test-Path -LiteralPath $collector_config -PathType Leaf)) { throw "CPU agent config not found: $collector_config" }
$collector_config = (Resolve-Path -LiteralPath $collector_config).Path
$config_document = Get-Content -LiteralPath $collector_config -Raw | ConvertFrom-Json
if (-not ($config_document.Agents | Where-Object { $_.Name -eq 'DiagnosticsHub.CpuAgent.dll' })) {
    throw "CPU config does not load DiagnosticsHub.CpuAgent.dll: $collector_config"
}
$config_sample_rate = $null
try {
    $cpu_agent = $config_document.Agents | Where-Object { $_.Name -eq 'DiagnosticsHub.CpuAgent.dll' } | Select-Object -First 1
    if ($null -ne $cpu_agent.Config.cpuSampleRate) { $config_sample_rate = [int]$cpu_agent.Config.cpuSampleRate }
}
catch { }

$session_id = [guid]::NewGuid().ToString()
$capture_path = Join-Path $output_path 'cpu.diagsession'
$metadata_path = Join-Path $output_path 'capture.json'
$collector_scratch = Join-Path $output_path 'collector-scratch'
$symbol_cache = Join-Path $output_path 'symbol-cache'
New-Item -ItemType Directory -Force -Path $collector_scratch, $symbol_cache | Out-Null

$target_process = $null
$process_owned = $false
$collector_started = $false
$start_exit_code = $null
$stop_exit_code = $null
$collector_status = $null
$run_state = 'Preparing'
$failure = $null
$started_utc = [DateTime]::UtcNow
$capture_started_utc = $null
$capture_stopped_utc = $null
$cpu_window_stopped_utc = $null
$cpu_baseline = $null
$cpu_final = $null
$target_path = $null
$arguments_snapshot = @($Arguments)
$target_info = $null
$analysis_path = Join-Path $output_path 'analysis'
$analysis_exit_code = $null
$target_pdbs = @()
$dot_net_path = $null

try {
    if ($PSCmdlet.ParameterSetName -eq 'Launch') {
        if (-not (Test-Path -LiteralPath $Executable -PathType Leaf)) { throw "Executable not found: $Executable" }
        $target_path = (Resolve-Path -LiteralPath $Executable).Path
        $launch_directory = if ($WorkingDirectory) { (Resolve-Path -LiteralPath $WorkingDirectory).Path } else { Split-Path -Parent $target_path }
        if (-not (Test-Path -LiteralPath $launch_directory -PathType Container)) { throw "Working directory not found: $launch_directory" }
        $start_info = [System.Diagnostics.ProcessStartInfo]::new()
        $start_info.FileName = $target_path
        $start_info.WorkingDirectory = $launch_directory
        $start_info.UseShellExecute = $false
        $start_info.CreateNoWindow = -not $Visible.IsPresent
        $start_info.WindowStyle = if ($Visible) { [System.Diagnostics.ProcessWindowStyle]::Normal } else { [System.Diagnostics.ProcessWindowStyle]::Hidden }
        foreach ($argument in $Arguments) { [void]$start_info.ArgumentList.Add($argument) }
        $target_process = [System.Diagnostics.Process]::new()
        $target_process.StartInfo = $start_info
        if (-not $target_process.Start()) { throw "Failed to launch target: $target_path" }
        $process_owned = $true
    }
    else {
        try { $target_process = [System.Diagnostics.Process]::GetProcessById($ProcessId) }
        catch { throw "Target process $ProcessId is not running." }
    }

    $target_info = Get-TargetInfo $target_process $target_path $arguments_snapshot
    if (-not $target_info.path) { throw "Could not resolve executable path for PID $($target_info.pid)." }
    if ($WarmupSeconds -gt 0) {
        $run_state = 'WarmingUp'
        for ($second = 0; $second -lt $WarmupSeconds; ++$second) {
            Start-Sleep -Seconds 1
            $target_process.Refresh()
            if ($target_process.HasExited) { throw "Target process exited during warm-up with code $($target_process.ExitCode)." }
        }
    }

    $start_arguments = @('start', $session_id, "/attach:$($target_info.pid)", "/loadConfig:$collector_config",
        "/scratchLocation:$collector_scratch", "/symbolCachePath:$symbol_cache")
    & $collector_path @start_arguments *> (Join-Path $output_path 'collector-start.log')
    $start_exit_code = $LASTEXITCODE
    if ($start_exit_code -ne 0) { throw "VSDiagnostics start failed with exit code $start_exit_code." }
    $status_arguments = @('status', $session_id)
    $status_timer = [System.Diagnostics.Stopwatch]::StartNew()
    do {
        $status_output = & $collector_path @status_arguments 2>&1
        $status_exit_code = $LASTEXITCODE
        $collector_status = ($status_output | Out-String).Trim()
        if ($status_exit_code -ne 0 -or $collector_status -notmatch '\bCreated\b') { break }
        Start-Sleep -Milliseconds 500
    } while ($status_timer.Elapsed.TotalSeconds -lt 5)
    $collector_status | Set-Content -LiteralPath (Join-Path $output_path 'collector-status-start.log')
    if ($status_exit_code -ne 0 -or $collector_status -notmatch '\bRunning\b') {
        throw "Collector session did not enter Running state (status exit $status_exit_code)."
    }
    $collector_started = $true

    $capture_started_utc = [DateTime]::UtcNow
    try { $cpu_baseline = $target_process.TotalProcessorTime } catch { }
    $run_state = 'Capturing'
    $duration_timer = [System.Diagnostics.Stopwatch]::StartNew()
    while ($duration_timer.Elapsed.TotalSeconds -lt $DurationSeconds) {
        $target_process.Refresh()
        if ($target_process.HasExited) { throw "Target process exited during capture with code $($target_process.ExitCode)." }
        $status_output = & $collector_path @status_arguments 2>&1
        $status_exit_code = $LASTEXITCODE
        $collector_status = ($status_output | Out-String).Trim()
        if ($status_exit_code -ne 0 -or $collector_status -notmatch '\bRunning\b') {
            throw "Collector session stopped before the capture duration completed."
        }
        $remaining_milliseconds = [Math]::Ceiling(($DurationSeconds - $duration_timer.Elapsed.TotalSeconds) * 1000)
        if ($remaining_milliseconds -gt 0) { Start-Sleep -Milliseconds ([Math]::Min(1000, $remaining_milliseconds)) }
    }
    try {
        $target_process.Refresh()
        if (-not $target_process.HasExited) {
            $cpu_final = $target_process.TotalProcessorTime
            $cpu_window_stopped_utc = [DateTime]::UtcNow
        }
    }
    catch { }
    $run_state = 'Captured'
}
catch {
    $failure = $_.Exception.Message
    $run_state = 'Failed'
}
finally {
    if ($collector_started) {
        $stop_arguments = @('stop', $session_id, "/output:$capture_path")
        & $collector_path @stop_arguments *> (Join-Path $output_path 'collector-stop.log')
        $stop_exit_code = $LASTEXITCODE
        $capture_stopped_utc = [DateTime]::UtcNow
        if ($stop_exit_code -ne 0) {
            if ($failure) { $failure += "; VSDiagnostics stop failed with exit code $stop_exit_code." }
            else { $failure = "VSDiagnostics stop failed with exit code $stop_exit_code." }
            $run_state = 'Failed'
        }
        else {
            $collector_status = 'Stopped'
        }
    }
    if ($process_owned -and $target_process -and -not $target_process.HasExited) {
        try {
            [void]$target_process.CloseMainWindow()
            if (-not $target_process.WaitForExit($ShutdownGraceSeconds * 1000) -and -not $target_process.HasExited) {
                $target_process.Kill($true)
                $target_process.WaitForExit(5000)
            }
        }
        catch {
            $cleanup_failure = "Could not clean up launched PID $($target_process.Id): $($_.Exception.Message)"
            if ($failure) { $failure += "; $cleanup_failure" } else { $failure = $cleanup_failure }
            $run_state = 'Failed'
        }
    }
    if ($target_process -and $process_owned) {
        try {
            $target_process.Refresh()
            if (-not $target_process.HasExited) {
                $cleanup_failure = "Launched process $($target_process.Id) is still running"
                if ($failure) { $failure += "; $cleanup_failure" } else { $failure = $cleanup_failure }
                $run_state = 'Failed'
            }
        }
        catch { }
    }
}

if ($run_state -eq 'Captured') {
    if (-not (Test-Path -LiteralPath $capture_path -PathType Leaf) -or (Get-Item -LiteralPath $capture_path).Length -le 0) {
        $failure = 'Collector stopped without producing a non-empty diagsession.'
        $run_state = 'Failed'
    }
}

if ($target_info.path) {
    $target_pdbs = @(Get-SymbolInputs $target_info.path $SymbolPath)
}
$collector_version = $null
try { $collector_version = (Get-Item -LiteralPath $collector_path).VersionInfo.FileVersion } catch { }
$actual_capture_seconds = $null
if ($capture_started_utc -and $capture_stopped_utc) {
    $actual_capture_seconds = [Math]::Round(($capture_stopped_utc - $capture_started_utc).TotalSeconds, 3)
}
$process_cpu_window_seconds = $null
if ($capture_started_utc -and $cpu_window_stopped_utc) {
    $process_cpu_window_seconds = [Math]::Round(($cpu_window_stopped_utc - $capture_started_utc).TotalSeconds, 3)
}
$target_cpu_seconds = $null
if ($null -ne $cpu_baseline -and $null -ne $cpu_final) {
    $target_cpu_seconds = [Math]::Round(($cpu_final - $cpu_baseline).TotalSeconds, 6)
}
$core_equivalent_cpu_percent = $null
$machine_cpu_percent = $null
if ($null -ne $cpu_baseline -and $null -ne $cpu_final -and $capture_started_utc -and $cpu_window_stopped_utc -and
    $cpu_window_stopped_utc -gt $capture_started_utc) {
    $cpu_window_seconds = ($cpu_window_stopped_utc - $capture_started_utc).TotalSeconds
    $cpu_seconds = ($cpu_final - $cpu_baseline).TotalSeconds
    $core_equivalent_cpu_percent = [Math]::Round(100.0 * $cpu_seconds / $cpu_window_seconds, 3)
    $machine_cpu_percent = [Math]::Round(100.0 * $cpu_seconds / ($cpu_window_seconds * [Environment]::ProcessorCount), 3)
}
$metadata = [ordered]@{
    schema_version = 1
    state = $run_state
    failure = $failure
    mode = $PSCmdlet.ParameterSetName
    collector = [ordered]@{
        path = $collector_path
        version = $collector_version
        start_exit_code = $start_exit_code
        stop_exit_code = $stop_exit_code
        status = $collector_status
    }
    session_id = $session_id
    cpu_config = Get-FileIdentity $collector_config
    sample_rate_hz = $config_sample_rate
    target = $target_info
    executable_arguments = $arguments_snapshot
    working_directory = if ($WorkingDirectory) { $WorkingDirectory } elseif ($target_path) { Split-Path -Parent $target_path } else { $null }
    warmup_seconds = $WarmupSeconds
    requested_duration_seconds = $DurationSeconds
    started_utc = $started_utc.ToString('o')
    capture_started_utc = if ($capture_started_utc) { $capture_started_utc.ToString('o') } else { $null }
    capture_stopped_utc = if ($capture_stopped_utc) { $capture_stopped_utc.ToString('o') } else { $null }
    actual_capture_seconds = $actual_capture_seconds
    process_cpu_window_seconds = $process_cpu_window_seconds
    target_cpu_seconds = $target_cpu_seconds
    core_equivalent_cpu_percent = $core_equivalent_cpu_percent
    machine_cpu_percent = $machine_cpu_percent
    launched_process_owned = $process_owned
    launched_process_exit_code = if ($process_owned -and $target_process.HasExited) { $target_process.ExitCode } else { $null }
    symbol_path = $SymbolPath
    pdb_files = $target_pdbs
    diagsession = Get-FileIdentity $capture_path
    analysis_directory = if (-not $NoAnalyze -and $run_state -eq 'Captured') { $analysis_path } else { $null }
    analyzer_exit_code = $analysis_exit_code
}
$metadata | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $metadata_path -Encoding utf8

if ($run_state -eq 'Captured' -and -not $NoAnalyze) {
    try {
    $dot_net_path = Resolve-DotNetPath $DotNet
    $analysis_arguments = @('all', '-i', $capture_path, '-o', $analysis_path, '-p', (Split-Path -Leaf $target_info.path), '--top', $Top.ToString(), '--force')
    if ($NoSystemSymbols) { $analysis_arguments += '--no-system-symbols' }
    if ($DeepSymbols) { $analysis_arguments += '--deep-symbols' }
    if ($CommandLines) { $analysis_arguments += '--command-lines' }
    if ($SymbolPath) { $analysis_arguments += @('--symbol-path', $SymbolPath) }
    if ($AnalyzerDll) {
        if (-not (Test-Path -LiteralPath $AnalyzerDll -PathType Leaf)) { throw "Analyzer DLL not found: $AnalyzerDll" }
        $analysis_arguments = @((Resolve-Path -LiteralPath $AnalyzerDll).Path) + $analysis_arguments
        & $dot_net_path @analysis_arguments *> (Join-Path $output_path 'analysis-console.log')
    }
    else {
        $analyze_script = Join-Path $PSScriptRoot '..\DiagSessionProfiler\Analyze-DiagSession.ps1'
        $wrapper_arguments = @('-NoProfile', '-File', $analyze_script, '-Diagsession', $capture_path, '-Output', $analysis_path,
            '-Process', (Split-Path -Leaf $target_info.path), '-Top', $Top, '-DotNet', $dot_net_path,
            '-BuildArtifactsRoot', (Join-Path $output_path 'analyzer-build'), '-Force')
        if ($NoSystemSymbols) { $wrapper_arguments += '-NoSystemSymbols' }
        if ($DeepSymbols) { $wrapper_arguments += '-DeepSymbols' }
        if ($CommandLines) { $wrapper_arguments += '-CommandLines' }
        if ($SymbolPath) { $wrapper_arguments += @('-SymbolPath', $SymbolPath) }
        $power_shell_path = (Get-Process -Id $PID -ErrorAction Stop).Path
        if (-not $power_shell_path) { throw 'Could not resolve the current PowerShell executable.' }
        & $power_shell_path @wrapper_arguments *> (Join-Path $output_path 'analysis-console.log')
    }
    $analysis_exit_code = $LASTEXITCODE
    if ($analysis_exit_code -ne 0) { throw "DiagSessionProfiler failed with exit code $analysis_exit_code. See analysis-console.log." }
    $profile_path = Join-Path $analysis_path 'profile.json'
    $report_path = Join-Path $analysis_path 'report.md'
    if (-not (Test-Path -LiteralPath $profile_path -PathType Leaf) -or -not (Test-Path -LiteralPath $report_path -PathType Leaf)) {
        throw 'Profiler exited successfully without producing report.md and profile.json.'
    }
    $profile = Get-Content -LiteralPath $profile_path -Raw | ConvertFrom-Json
    if ([int]$profile.capture.target_samples -le 0) { throw 'The analyzed target has zero CPU samples; capture is not usable.' }
    $metadata.analyzer_exit_code = $analysis_exit_code
    $metadata.analyzed_target_samples = [int]$profile.capture.target_samples
    $resolved_samples = 0
    if ($profile.symbol_sources) {
        foreach ($source in $profile.symbol_sources.PSObject.Properties) {
            if ($source.Name -ne 'unresolved') { $resolved_samples += [int]$source.Value }
        }
    }
    $metadata.symbol_resolution_coverage = [Math]::Round($resolved_samples / [Math]::Max(1, [int]$profile.capture.target_samples), 4)
    $metadata | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $metadata_path -Encoding utf8
    Write-Output "Capture and analysis completed: $output_path"
    Write-Output "Samples: $($profile.capture.target_samples); symbol coverage: $([Math]::Round(100 * $metadata.symbol_resolution_coverage, 1))%"
    }
    catch {
        $run_state = 'AnalysisFailed'
        $failure = $_.Exception.Message
        $metadata.state = $run_state
        $metadata.failure = $failure
        $metadata.analyzer_exit_code = $analysis_exit_code
        $metadata | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $metadata_path -Encoding utf8
        throw
    }
}
elseif ($run_state -eq 'Captured') {
    Write-Output "Capture completed: $capture_path"
}

if ($run_state -eq 'Failed') { throw "VS CPU capture failed: $failure. See $metadata_path and collector logs." }
