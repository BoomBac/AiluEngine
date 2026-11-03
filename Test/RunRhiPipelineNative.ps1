param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [switch]$EnableGBV
)
$ErrorActionPreference = 'Stop'
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
$artifact_root = [IO.Path]::GetFullPath('F:\AiluEngine\TestArtifacts\')
if (-not $output_path.StartsWith($artifact_root, [StringComparison]::OrdinalIgnoreCase)) { throw 'Output must be under F:\AiluEngine\TestArtifacts\' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh output directory.' }
$exe_path = (Resolve-Path -LiteralPath $Executable).Path
$engine_path = Join-Path (Split-Path -Parent $exe_path) 'Engine_d.dll'
if (-not (Test-Path -LiteralPath $engine_path)) { throw 'The standalone production converter test needs Engine_d.dll beside the executable.' }
$parent_path = Split-Path -Parent $output_path
New-Item -ItemType Directory -Path $parent_path -Force | Out-Null
$stdout_path = $output_path + '.stdout.log'
$stderr_path = $output_path + '.stderr.log'
$arguments = @('--output', ('"' + $output_path + '"'))
if ($EnableGBV) { $arguments += '--gbv' }
$process = $null
$exit_code = -1
$timed_out = $false
try {
    $process = Start-Process -FilePath $exe_path -ArgumentList $arguments -WorkingDirectory $parent_path `
        -WindowStyle Hidden -PassThru -RedirectStandardOutput $stdout_path -RedirectStandardError $stderr_path
    $deadline = [DateTime]::UtcNow.AddSeconds(180)
    while (-not $process.WaitForExit(1000)) {
        if ([DateTime]::UtcNow -gt $deadline) { $timed_out = $true; break }
    }
    if (-not $timed_out) { $process.Refresh(); $exit_code = $process.ExitCode }
} finally {
    if ($process -and -not $process.HasExited) { Stop-Process -Id $process.Id; $process.WaitForExit() }
    New-Item -ItemType Directory -Path $output_path -Force | Out-Null
    foreach ($stream in @(@($stdout_path, 'stdout.log'), @($stderr_path, 'stderr.log'))) {
        if (Test-Path -LiteralPath $stream[0]) { Move-Item -LiteralPath $stream[0] -Destination (Join-Path $output_path $stream[1]) }
    }
}
@{Executable=$exe_path; Arguments=$arguments; ExitCode=$exit_code; TimedOut=$timed_out;
    ExecutableSHA256=(Get-FileHash -LiteralPath $exe_path).Hash; EngineSHA256=(Get-FileHash -LiteralPath $engine_path).Hash;
    Windows=(Get-CimInstance Win32_OperatingSystem | Select-Object Caption, Version);
    GPU=(Get-CimInstance Win32_VideoController | Select-Object Name, DriverVersion)
} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $output_path 'run-summary.json') -Encoding utf8
($exe_path + ' ' + ($arguments -join ' ')) | Set-Content -LiteralPath (Join-Path $output_path 'command.txt') -Encoding utf8
Get-Content -LiteralPath (Join-Path $output_path 'stderr.log') -Tail 8
Get-Content -LiteralPath (Join-Path $output_path 'stdout.log') -Tail 5
Write-Output "PIPELINE_NATIVE_EXIT=$exit_code TIMED_OUT=$timed_out"
exit $exit_code
