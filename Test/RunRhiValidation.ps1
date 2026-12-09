param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$RenderCpuCase,
    [ValidateSet('RG-UAV', 'RESIZE-CHURN', 'FRAME-POOL', 'FRAME-SLOT', 'BASE-01', 'BASE-02', 'BASE-03', 'BASE-04', 'BASE-05', 'BASE-06', 'BASE-07', 'BASE-08',
        'CREATE-SCENES', 'PERF-COMPUTE', 'PERF-RESIZE', 'DESC-RING', 'DESC-BINDLESS', 'DESC-WORKER', 'DESC-IMGUI',
        'STATE-CORRECTNESS', 'STATE-LIFETIME', 'STATE-NATIVE-CONTROL', 'STATE-OVERLAY', 'STATE-SUBMIT-FAILURE', 'RG-IMPORT',
        'CMD-WORKER', 'CMD-POSTSUBMIT', 'CMD-RESIZE-STOP', 'CMD-FLUSH', 'CMD-STREAMING',
        'FORMAT-LEGACY', 'TEXTURE-POOL', 'TEXTURE-INTEGRATION', 'TEXTURE-CPU',
        'UPLOAD-PAGE', 'GPU-HEAP-NATIVE', 'GPU-HEAP-TELEMETRY', 'GPU-HEAP-STRESS', 'GPU-HEAP-LIFETIME', 'GPU-HEAP-ACTIVATION', 'GPU-HEAP-PRODUCTION', 'BUFFER-READBACK', 'BUFFER-POOL', 'BUFFER-DYNAMIC', 'GEOMETRY-VERSIONS', 'VIEW-INTEGRATION', 'VIEW-MIPMAP', 'BIND-INTEGRATION', 'BIND-GRAPHICS-UAV',
        'BIND-LIBRARY', 'DEVICE-INTEGRATION', 'SKY-CUBEMAP', 'COLOR-ONLY', 'PIX-MULTIWINDOW', 'RG-CONTRACT', 'BUSINESS-BRIDGE',
        'RG-STATIC', 'DRAW-CAPTURE-PROTOTYPE', 'BIND-NULL', 'CAPTURED-TEXTURE', 'FORMAT-PREVIEW', 'FRAME-INTER', 'GRAPHICS-CAPTURE', 'GRAPHICS-FULL-FRAME', 'IMGUI-PAYLOAD', 'INTEGER-BC', 'LENSFLARE-CBUFFER', 'QUEUED-OWNERS', 'RT-LEASE', 'SCENE-BOUNDARY', 'VOLUME-PREVIEW', 'VOLUME-PREVIEW-AUDIT')][string]$Case = 'RG-UAV',
    [uint32]$Seed = 17,
    [ValidateRange(1, 100000)][int]$Iterations = 12,
    [ValidateRange(0, 10000)][int]$Warmup = 30,
    [ValidateRange(1, 3600)][int]$TimeoutSeconds = 180,
    [switch]$EnableGBV,
    [switch]$NoStatistics,
    [string]$ArtifactRoot = 'F:\AiluEngine\TestArtifacts'
)
$ErrorActionPreference = 'Stop'
if ($RenderCpuCase -and $Case -ne 'CREATE-SCENES') { throw '-RenderCpuCase requires -Case CREATE-SCENES.' }
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
$artifact_root = [IO.Path]::GetFullPath($ArtifactRoot).TrimEnd('\','/') + [IO.Path]::DirectorySeparatorChar
if (-not $output_path.StartsWith($artifact_root, [StringComparison]::OrdinalIgnoreCase)) { throw 'Output must be under ArtifactRoot.' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh output directory.' }
$exe_path = (Resolve-Path -LiteralPath $Executable).Path
$repo_path = Split-Path -Parent $PSScriptRoot
# Logs live beside the fixture project but the executable itself creates the fresh output directory.
$stdout_path = $output_path + '.stdout.log'
$stderr_path = $output_path + '.stderr.log'
$arguments = @('--case', $Case, '--seed', $Seed, '--iterations', $Iterations, '--output', ('"' + $output_path + '"'))
$arguments += @('--warmup', $Warmup)
if ($EnableGBV) { $arguments += '--gbv' }
if ($NoStatistics) { $arguments += '--no-statistics' }
if ($RenderCpuCase) { $arguments += @('--render-cpu-case', $RenderCpuCase) }
$protected_files = @('Editor\EngineConfig.json', 'Editor\EditorConfig.json', 'Editor\dock_layout.json',
    'Engine\Res\Materials\StandardPBR.alasset', 'FileAppender_log.txt', 'imgui.ini', 'render_graph.dot', 'render_graph_timeline.dot')
$before = @{}
foreach ($relative in $protected_files) {
    $path = Join-Path $repo_path $relative
    $before[$relative] = if (Test-Path -LiteralPath $path) { (Get-FileHash -LiteralPath $path).Hash } else { $null }
}
$process = $null
$exit_code = -1
$timed_out = $false
try {
    $process = Start-Process -FilePath $exe_path -ArgumentList $arguments -WorkingDirectory (Split-Path -Parent $output_path) `
        -WindowStyle Hidden -PassThru -RedirectStandardOutput $stdout_path -RedirectStandardError $stderr_path
    $null = $process.Handle # Retain the native handle so Windows PowerShell can still read ExitCode after process exit.
    @{PID=$process.Id; Executable=$exe_path; StartTimeUtcTicks=$process.StartTime.ToUniversalTime().Ticks} |
        ConvertTo-Json | Set-Content -LiteralPath ($output_path + '.process.json') -Encoding utf8
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while (-not $process.WaitForExit(1000)) {
        if ([DateTime]::UtcNow -gt $deadline) { $timed_out = $true; break }
    }
    if (-not $timed_out) {
        $process.WaitForExit()
        $exit_code = $process.ExitCode
        if ($null -eq $exit_code) { throw 'Process exit code unavailable; cannot accept this run.' }
    }
} finally {
    if ($process -and -not $process.HasExited) { Stop-Process -Id $process.Id; $process.WaitForExit() }
    New-Item -ItemType Directory -Path $output_path -Force | Out-Null
    $integrity = foreach ($relative in $protected_files) {
        $path = Join-Path $repo_path $relative
        $after = if (Test-Path -LiteralPath $path) { (Get-FileHash -LiteralPath $path).Hash } else { $null }
        [pscustomobject]@{Path=$relative; Before=$before[$relative]; After=$after; Unchanged=($before[$relative] -eq $after)}
    }
    $integrity | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $output_path 'workspace-integrity.json') -Encoding utf8
    Move-Item -LiteralPath $stdout_path -Destination (Join-Path $output_path 'stdout.log') -ErrorAction SilentlyContinue
    Move-Item -LiteralPath $stderr_path -Destination (Join-Path $output_path 'stderr.log') -ErrorAction SilentlyContinue
}
@{Executable=$exe_path; PID=$process.Id; Arguments=$arguments; ExitCode=$exit_code; TimedOut=$timed_out; TimeoutSeconds=$TimeoutSeconds;
    ExecutableSHA256=(Get-FileHash -LiteralPath $exe_path).Hash;
    GitSHA=(& git -c "safe.directory=$($repo_path.Replace('\','/'))" -C $repo_path rev-parse HEAD);
    EngineSHA256=(Get-FileHash -LiteralPath (Join-Path (Split-Path -Parent $exe_path) 'Engine_d.dll')).Hash;
    Windows=(Get-CimInstance Win32_OperatingSystem | Select-Object Caption, Version);
    GPU=(Get-CimInstance Win32_VideoController | Select-Object Name, DriverVersion)
} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $output_path 'run-summary.json') -Encoding utf8
($exe_path + ' ' + ($arguments -join ' ')) | Set-Content -LiteralPath (Join-Path $output_path 'command.txt') -Encoding utf8
Get-Content -LiteralPath (Join-Path $output_path 'stderr.log') -Tail 8
Get-Content -LiteralPath (Join-Path $output_path 'stdout.log') -Tail 5
Write-Output "SMOKE_EXIT=$exit_code TIMED_OUT=$timed_out"
if ($integrity.Unchanged -contains $false) { throw 'Workspace file changed; see workspace-integrity.json.' }
exit $exit_code
