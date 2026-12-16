#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $smoke,
    [Parameter(Mandatory)][string] $output
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
. (Join-Path $repo 'Scripts/Parallel/Peripheral.Common.ps1')
$output = FullPath $output
$base = 'F:\AiluEngine\TestArtifacts\game-creation-toolkit\m1'
if (-not (IsWithin $output $base) -or (Test-Path -LiteralPath $output)) { throw 'Use a new M1 task directory' }
NoReparse $output
$lock = $null
$process = $null
try {
    $lock = AcquireResourceLock 'game-creation-m1-smoke' 'Desktop'
    $conflicts = @(Get-Process | Where-Object { $_.ProcessName -match '^(Editor|Player|Tracy|RenderDoc|qrenderdoc|MeshPlacementAutomationSmoke)$' })
    if ($conflicts.Count) { throw "Conflicting native processes $($conflicts.Id -join ', ')" }
    NewDirectory $output
    NewDirectory (Join-Path $output 'temp')
    $start = [Diagnostics.ProcessStartInfo]::new((FullPath $smoke))
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.WorkingDirectory = $output
    foreach ($argument in @((Join-Path $output 'run'), '--expected-tests', $output)) { $start.ArgumentList.Add($argument) }
    foreach ($name in @('TEMP', 'TMP')) { $start.Environment[$name] = Join-Path $output 'temp' }
    $process = [Diagnostics.Process]::Start($start)
    $lock.owner.child_pid = $process.Id
    $lock.owner.child_start_ticks = $process.StartTime.ToUniversalTime().Ticks
    WriteLockOwner $lock.stream $lock.owner
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    $process.WaitForExit()
    [IO.File]::WriteAllText((Join-Path $output 'stdout.log'), $stdout.GetAwaiter().GetResult())
    [IO.File]::WriteAllText((Join-Path $output 'stderr.log'), $stderr.GetAwaiter().GetResult())
    WriteJson (Join-Path $output 'exit.json') @{ exit_code = $process.ExitCode; executable = $smoke }
    if ($process.ExitCode -ne 0) { throw "Smoke failed with exit code $($process.ExitCode)" }
}
finally {
    if ($process -and -not $process.HasExited) { $process.WaitForExit() }
    if ($process) { $process.Dispose() }
    if ($lock) { $lock.stream.Dispose() }
}
