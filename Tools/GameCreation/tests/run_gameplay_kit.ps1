#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $editor,
    [Parameter(Mandatory)][string] $mcp,
    [string] $build_tool,
    [string] $player_suite,
    [string] $visual_from,
    [Parameter(Mandatory)][string] $output
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
. (Join-Path $repo 'Scripts/Parallel/Peripheral.Common.ps1')
$output = FullPath $output
$base = 'F:\AiluEngine\TestArtifacts\game-creation-toolkit\m4'
if (-not (IsWithin $output $base) -or (Test-Path -LiteralPath $output)) {
    throw 'Use a new directory below the M4 artifact root'
}
NoReparse $output
if (-not $visual_from -and (-not $build_tool -or -not $player_suite)) { throw 'Build tool and Player suite are required for full acceptance' }
if ($visual_from -and -not (Test-Path -LiteralPath (Join-Path $visual_from 'report.json') -PathType Leaf)) { throw 'Missing source run report' }
$files = @($editor, $mcp)
if (-not $visual_from) { $files += @($build_tool, (Join-Path $player_suite 'Player.exe')) }
foreach ($file in $files) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing binary $file" }
}
$lock = $null
$process = $null
try {
    $lock = AcquireResourceLock 'game-creation-m4' 'Desktop'
    $conflicts = @(Get-Process | Where-Object { $_.ProcessName -match '^(Editor|Player|Tracy|RenderDoc|qrenderdoc)$' })
    if ($conflicts.Count) { throw "Conflicting native processes $($conflicts.Id -join ', ')" }
    NewDirectory $output
    NewDirectory (Join-Path $output 'temp')
    $start = [Diagnostics.ProcessStartInfo]::new((ResolveApplication 'python'))
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WorkingDirectory = $output
    if ($visual_from) {
        $arguments = @('-B', (Join-Path $PSScriptRoot 'gameplay_kit_visual.py'), '--repo', $repo,
                       '--editor', $editor, '--mcp', $mcp, '--source', $visual_from, '--output', $output)
    }
    else {
        $arguments = @('-B', (Join-Path $PSScriptRoot 'gameplay_kit_acceptance.py'), '--repo', $repo,
                       '--editor', $editor, '--mcp', $mcp, '--build-tool', $build_tool,
                       '--player-suite', $player_suite, '--output', $output)
    }
    foreach ($argument in $arguments) {
        $start.ArgumentList.Add($argument)
    }
    foreach ($name in @('TEMP', 'TMP')) { $start.Environment[$name] = Join-Path $output 'temp' }
    $start.Environment['PYTHONDONTWRITEBYTECODE'] = '1'
    $process = [Diagnostics.Process]::Start($start)
    $lock.owner.child_pid = $process.Id
    $lock.owner.child_start_ticks = $process.StartTime.ToUniversalTime().Ticks
    WriteLockOwner $lock.stream $lock.owner
    $process.WaitForExit()
    if ($process.ExitCode -ne 0) { throw "Acceptance failed with exit code $($process.ExitCode)" }
}
finally {
    if ($process -and -not $process.HasExited) { $process.WaitForExit() }
    if ($process) { $process.Dispose() }
    if ($lock) { $lock.stream.Dispose() }
}
