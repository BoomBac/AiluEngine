#requires -Version 7.0
param(
    [Parameter(Mandatory)][string]$Case,
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$BuildDirectory,
    [Parameter(Mandatory)][string]$OutputRoot,
    [string]$SceneFixtureRoot,
    [string]$GoldenReference,
    [uint32]$Seed = 17,
    [int]$WarmupFrames = 120,
    [int]$SampleFrames = 120,
    [int]$Repeats = 3,
    [int]$TimeoutSeconds = 300,
    [switch]$NoStatistics,
    [switch]$EnableGBV,
    [int]$Size = 1000,
    [int]$Workers = 4
)
$ErrorActionPreference = 'Stop'
$arguments = @('-B', (Join-Path $PSScriptRoot 'RunBenchmark.py'), '--case', $Case, '--executable', $Executable,
    '--build-directory', $BuildDirectory, '--output-root', $OutputRoot, '--seed', $Seed, '--warmup-frames', $WarmupFrames,
    '--sample-frames', $SampleFrames, '--repeats', $Repeats, '--timeout-seconds', $TimeoutSeconds, '--size', $Size, '--workers', $Workers)
if ($SceneFixtureRoot) { $arguments += @('--fixture-root', $SceneFixtureRoot) }
if ($GoldenReference) { $arguments += @('--golden-reference', $GoldenReference) }
if ($NoStatistics) { $arguments += '--no-statistics' }
if ($EnableGBV) { $arguments += '--gbv' }
& python @arguments
exit $LASTEXITCODE
