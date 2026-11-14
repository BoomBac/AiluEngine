param(
    [Parameter(Mandatory = $true)]
    [string]$ExecutablePath,
    [string]$ArtifactRoot = 'F:\AiluEngine\TestArtifacts\sun-visibility-gpu-smoke'
)

$resolved_executable = (Resolve-Path -LiteralPath $ExecutablePath).Path
$run_id = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
$run_directory = Join-Path $ArtifactRoot $run_id
New-Item -ItemType Directory -Path $run_directory -Force | Out-Null
$stdout_path = Join-Path $run_directory 'stdout.log'
$stderr_path = Join-Path $run_directory 'stderr.log'
$argument = '"' + $run_directory + '"'
$process = Start-Process -FilePath $resolved_executable -ArgumentList $argument -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput $stdout_path -RedirectStandardError $stderr_path
$process_id = $process.Id
Write-Output "Started hidden SunVisibilityGpuSmoke PID=$process_id"
Write-Output "Artifacts: $run_directory"
Wait-Process -Id $process_id
$process.Refresh()
$exit_code = $process.ExitCode
Set-Content -LiteralPath (Join-Path $run_directory 'process_exit_code.txt') -Value $exit_code
Get-Content -LiteralPath $stdout_path
if ((Get-Item -LiteralPath $stderr_path).Length -gt 0) { Get-Content -LiteralPath $stderr_path }
Write-Output "Exit code: $exit_code"
exit $exit_code
