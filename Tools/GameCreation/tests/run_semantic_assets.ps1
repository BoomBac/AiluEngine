#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $editor,
    [Parameter(Mandatory)][string] $mcp,
    [Parameter(Mandatory)][string] $output,
    [switch] $smoke_only,
    [string] $inventory
)
$ErrorActionPreference = 'Stop'
if ([bool]$smoke_only -eq [bool]$inventory) { throw 'Select exactly one of -smoke_only or -inventory' }
if ($inventory -and -not (Test-Path -LiteralPath $inventory -PathType Leaf)) { throw 'Missing inventory' }
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
. (Join-Path $repo 'Scripts/Parallel/Peripheral.Common.ps1')
$output = FullPath $output
$base = 'F:\AiluEngine\TestArtifacts\game-creation-toolkit\m3'
if (-not (IsWithin $output $base) -or (Test-Path -LiteralPath $output)) {
    throw 'Use a new directory below the M3 artifact root'
}
NoReparse $output
foreach ($file in @($editor, $mcp)) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing binary $file" }
}
$lock = $null
$process = $null
try {
    $lock = AcquireResourceLock 'game-creation-m3' 'Desktop'
    $conflicts = @(Get-Process | Where-Object { $_.ProcessName -match '^(Editor|Player|Tracy|RenderDoc|qrenderdoc)$' })
    if ($conflicts.Count) { throw "Conflicting native processes $($conflicts.Id -join ', ')" }
    NewDirectory $output
    NewDirectory (Join-Path $output 'temp')
    $start = [Diagnostics.ProcessStartInfo]::new((ResolveApplication 'python'))
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WorkingDirectory = $output
    foreach ($argument in @('-B', (Join-Path $PSScriptRoot 'semantic_assets_acceptance.py'), '--repo', $repo, '--editor', $editor,
                            '--mcp', $mcp, '--output', $output)) {
        $start.ArgumentList.Add($argument)
    }
    if ($smoke_only) { $start.ArgumentList.Add('--smoke-only') }
    if ($inventory) { $start.ArgumentList.Add('--inventory'); $start.ArgumentList.Add((Resolve-Path -LiteralPath $inventory).Path) }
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
