<#
.SYNOPSIS
    Runs DiagSessionProfiler on a Visual Studio .diagsession file and prints the LLM ready outputs.

.EXAMPLE
    pwsh Tools/DiagSessionProfiler/Analyze-DiagSession.ps1 -Diagsession D:\profiles\opti_baseline.diagsession

.EXAMPLE
    pwsh Tools/DiagSessionProfiler/Analyze-DiagSession.ps1 -Diagsession .\opti.diagsession -Process Editor.exe -Top 60 -Force
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Diagsession,
    [string]$Output,
    [string]$Process,
    [int]$Top = 40,
    [string]$Cache,
    [string]$SymbolPath,
    [string]$DotNet,
    [string]$BuildArtifactsRoot,
    [switch]$DeepSymbols,
    [switch]$NoSystemSymbols,
    [switch]$CommandLines,
    [switch]$Force,
    [switch]$KeepIntermediate,
    [switch]$NoBuild,
    [string[]]$AdditionalArgs = @()
)

$ErrorActionPreference = 'Stop'
$project = Join-Path $PSScriptRoot 'DiagSessionProfiler.csproj'
$input_path = (Resolve-Path -LiteralPath $Diagsession).Path
$dotnet_path = $DotNet
if (-not $dotnet_path) {
    $dotnet_command = Get-Command dotnet.exe -ErrorAction SilentlyContinue
    if ($dotnet_command) { $dotnet_path = $dotnet_command.Source }
    elseif (Test-Path -LiteralPath 'C:/Program Files/dotnet/dotnet.exe') { $dotnet_path = 'C:/Program Files/dotnet/dotnet.exe' }
    else { throw 'dotnet.exe was not found; pass -DotNet <path>.' }
}
if (-not (Test-Path -LiteralPath $dotnet_path -PathType Leaf)) { throw "dotnet.exe not found: $dotnet_path" }

if ($Output) {
    $output_path = [System.IO.Path]::GetFullPath($Output)
}
else {
    $default_root = 'F:/AiluEngine/TestArtifacts/DiagSessionProfiler'
    New-Item -ItemType Directory -Force -Path $default_root | Out-Null
    $output_name = [System.IO.Path]::GetFileNameWithoutExtension($input_path) + '-' + [guid]::NewGuid().ToString('N')
    $output_path = Join-Path $default_root $output_name
}

$build_root = $null
if ($BuildArtifactsRoot) {
    $build_root = [System.IO.Path]::GetFullPath($BuildArtifactsRoot)
    if (-not $build_root.StartsWith('F:\AiluEngine\TestArtifacts\', [System.StringComparison]::OrdinalIgnoreCase)) {
        throw '-BuildArtifactsRoot must be under F:\AiluEngine\TestArtifacts\.'
    }
}
elseif (-not $NoBuild -and $output_path.StartsWith('F:\AiluEngine\TestArtifacts\', [System.StringComparison]::OrdinalIgnoreCase)) {
    $build_root = Join-Path $output_path 'analyzer-build'
}
elseif (-not $NoBuild) {
    $default_root = 'F:/AiluEngine/TestArtifacts/DiagSessionProfiler'
    New-Item -ItemType Directory -Force -Path $default_root | Out-Null
    $build_root = Join-Path $default_root ('build-' + [guid]::NewGuid().ToString('N'))
}

$build_arguments = @('build', $project, '-v', 'q', '--nologo')
if ($build_root) {
    New-Item -ItemType Directory -Force -Path $build_root | Out-Null
    $build_arguments += @('--artifacts-path', $build_root)
    $dll = Join-Path $build_root 'bin/DiagSessionProfiler/debug/DiagSessionProfiler.dll'
}
else {
    # Preserve explicit -NoBuild use of the prebuilt checkout tool; this path is read-only.
    $dll = Join-Path $PSScriptRoot 'bin/Debug/net8.0/DiagSessionProfiler.dll'
}

$source_files = Get-ChildItem -Path $PSScriptRoot -Filter *.cs -Recurse -File
$needs_build = $NoBuild.IsPresent -eq $false -and (
    -not (Test-Path $dll) -or
    (Get-Item $dll).LastWriteTime -lt ($source_files | Sort-Object LastWriteTime -Descending | Select-Object -First 1).LastWriteTime
)

if (-not (Test-Path $dll) -and $NoBuild) {
    throw "-NoBuild was requested, but the parser DLL is missing: $dll. Run without -NoBuild or pass a valid -BuildArtifactsRoot."
}

if ($needs_build) {
    Write-Host 'building DiagSessionProfiler...'
    & $dotnet_path @build_arguments | Write-Host
    if ($LASTEXITCODE -ne 0) { throw 'build failed' }
}

$arguments = @($dll, 'all', '-i', $input_path, '-o', $output_path, '--top', $Top)

if ($Cache) { $arguments += @('-c', $Cache) }
if ($Process) { $arguments += @('-p', $Process) }
if ($SymbolPath) { $arguments += @('--symbol-path', $SymbolPath) }
if ($DeepSymbols) { $arguments += '--deep-symbols' }
if ($NoSystemSymbols) { $arguments += '--no-system-symbols' }
if ($CommandLines) { $arguments += '--command-lines' }
if ($Force) { $arguments += '--force' }
if ($KeepIntermediate) { $arguments += '--keep-intermediate' }
$arguments += $AdditionalArgs

& $dotnet_path @arguments
if ($LASTEXITCODE -ne 0) { throw "DiagSessionProfiler failed with exit code $LASTEXITCODE" }

$output_dir = $output_path
Write-Host ''
Write-Host 'outputs:' -ForegroundColor Green
foreach ($file in 'report.md', 'profile.json', 'prompt.md', 'run.log') {
    $path = Join-Path $output_dir $file
    if (Test-Path $path) {
        Write-Host ("  {0}  ({1:N0} bytes)" -f $path, (Get-Item $path).Length)
    }
}
Write-Host ''
Write-Host 'next: paste report.md into an LLM together with the instruction from prompt.md' -ForegroundColor Cyan
