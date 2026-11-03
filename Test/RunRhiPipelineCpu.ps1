param(
    [Parameter(Mandatory)][string]$ExecutableDirectory,
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_path.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Use the F: test artifact root.' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh output directory.' }
New-Item -ItemType Directory -Path $output_path | Out-Null
$exe_path = (Resolve-Path -LiteralPath $ExecutableDirectory).Path
$runs = @()
foreach ($name in @('RhiPipelineTypesSmoke', 'RhiPipelineLegacySmoke', 'PsoKeySmoke', 'PsoRecipeSmoke', 'PsoRecipeCacheSmoke',
                    'PsoRuntimeLifecycleSmoke', 'PsoKeySmokeReverse')) {
    $directory = Join-Path $output_path $name
    New-Item -ItemType Directory -Path $directory | Out-Null
    $target = if ($name -eq 'PsoKeySmokeReverse') { 'PsoKeySmoke' } else { $name }
    $executable = Join-Path $exe_path ($target + '.exe')
    $arguments = @()
    if ($name -eq 'PsoRecipeCacheSmoke') { $arguments = @('"' + (Join-Path $directory 'cache') + '"') }
    if ($name -eq 'PsoKeySmokeReverse') { $arguments = @('--reverse') }
    $start = @{
        FilePath = $executable; WorkingDirectory = $directory; WindowStyle = 'Hidden'; PassThru = $true
        RedirectStandardOutput = (Join-Path $directory 'stdout.log'); RedirectStandardError = (Join-Path $directory 'stderr.log')
    }
    if ($arguments.Count) { $start.ArgumentList = $arguments }
    $process = Start-Process @start
    $timed_out = $false
    try {
        $deadline = [DateTime]::UtcNow.AddSeconds(90)
        while (-not $process.WaitForExit(1000)) {
            if ([DateTime]::UtcNow -gt $deadline) { $timed_out = $true; break }
        }
        if ($timed_out) { Stop-Process -Id $process.Id; $process.WaitForExit() }
        $process.Refresh()
        $code = if ($timed_out) { -1 } else { $process.ExitCode }
    } finally {
        if (-not $process.HasExited) { Stop-Process -Id $process.Id; $process.WaitForExit() }
    }
    $code | Set-Content -LiteralPath (Join-Path $directory 'exit-code.txt')
    ($executable + ' ' + ($arguments -join ' ')) | Set-Content -LiteralPath (Join-Path $directory 'command.txt')
    $run = [pscustomobject]@{
        name = $name; log = (Join-Path $directory 'stdout.log'); exit_file = (Join-Path $directory 'exit-code.txt')
        ExitCode = $code; TimedOut = $timed_out; ExecutableSHA256 = (Get-FileHash -LiteralPath $executable).Hash
    }
    $run | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $directory 'run-summary.json')
    $runs += $run
    Write-Output "$name EXIT=$code TIMED_OUT=$timed_out"
    Get-Content -LiteralPath (Join-Path $directory 'stdout.log') -Tail 2
}
$runs | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $output_path 'cpu-runs.json')
if (@($runs | Where-Object { $_.ExitCode -ne 0 -or $_.TimedOut }).Count) { exit 1 }
exit 0
