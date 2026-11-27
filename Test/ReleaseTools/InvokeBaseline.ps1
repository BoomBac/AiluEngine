#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $binaries,
    [Parameter(Mandatory)][string] $packages,
    [Parameter(Mandatory)][string] $evidence_root
)
$ErrorActionPreference = 'Stop'
$evidence_root = [IO.Path]::GetFullPath($evidence_root)
if (-not $evidence_root.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Evidence must be in a dedicated F:\AiluEngine\TestArtifacts directory.'
}
if (Test-Path -LiteralPath $evidence_root) { throw 'Evidence directory already exists; choose a fresh run.' }
$null = New-Item -ItemType Directory -Path $evidence_root
$checks = [Collections.Generic.List[object]]::new()
$commands = [Collections.Generic.List[object]]::new()
function Require([bool] $condition, [string] $name) {
    $checks.Add(@{ name = $name; passed = $condition })
    if (-not $condition) { throw "FAIL: $name" }
}
function Run([string] $name, [string] $executable, [string[]] $arguments, [int] $expected_exit) {
    $start = [Diagnostics.ProcessStartInfo]::new($executable)
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WorkingDirectory = $evidence_root
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    foreach ($argument in $arguments) { $start.ArgumentList.Add($argument) }
    $process = [Diagnostics.Process]::new()
    $process.StartInfo = $start
    try {
        if (-not $process.Start()) { throw "Cannot start $executable" }
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(180000)) {
            $process.Kill($true)
            $process.WaitForExit()
            throw "$name exceeded 180 seconds; stopped owned process tree."
        }
        [IO.File]::WriteAllText((Join-Path $evidence_root "$name.stdout.log"), $stdout.GetAwaiter().GetResult())
        [IO.File]::WriteAllText((Join-Path $evidence_root "$name.stderr.log"), $stderr.GetAwaiter().GetResult())
        $commands.Add(@{ executable = $executable; arguments = $arguments; exit_code = $process.ExitCode; expected_exit = $expected_exit })
        Require ($process.ExitCode -eq $expected_exit) "$name exit $expected_exit"
    }
    finally { $process.Dispose() }
}
$result = 'FAIL'
try {
    $binaries = [IO.Path]::GetFullPath($binaries)
    # These imports are confirmed by dumpbin /dependents on this checkout's Engine_d.dll.
    # The baseline smoke targets copy Engine_d.dll but omit its runtime DLLs.
    $worktree = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
    $dependencies = @(
        (Join-Path $packages 'fbxsdk\lib\vs2019\x64\debug\libfbxsdk.dll'),
        (Join-Path $packages 'dxc\bin\x64\dxcompiler.dll'),
        (Join-Path $packages 'dxc\bin\x64\dxil.dll'),
        (Join-Path $worktree 'Engine\Ext\pix\WinPixEventRuntime.dll')
    )
    $inventory = foreach ($source in $dependencies) {
        $destination = Join-Path $binaries ([IO.Path]::GetFileName($source))
        $source_hash = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
        if (Test-Path -LiteralPath $destination) {
            Require ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -eq $source_hash) "runtime DLL agrees: $destination"
        }
        else { Copy-Item -LiteralPath $source -Destination $destination }
        @{ source = $source; destination = $destination; sha256 = $source_hash }
    }
    $inventory | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $evidence_root 'runtime-dependencies.json')
    foreach ($name in @('AiluBuild', 'BuildCliSmoke', 'PackageBuilderSmoke')) {
        Require (Test-Path -LiteralPath (Join-Path $binaries "$name.exe")) "$name executable exists"
    }
    # Audited baseline smokes are CPU-only. PackageBuilderSmoke uses a text Player fixture; it never launches it.
    $unicode_root = Join-Path $evidence_root 'Unicode 空格路径'
    $null = New-Item -ItemType Directory -Path $unicode_root
    Run 'cli-smoke' (Join-Path $binaries 'BuildCliSmoke.exe') @($unicode_root) 0
    Run 'package-smoke' (Join-Path $binaries 'PackageBuilderSmoke.exe') @($evidence_root) 0
    $cli = @(Get-ChildItem -LiteralPath $unicode_root -Directory -Filter 'BuildCliSmoke_*')
    Require ($cli.Count -eq 1) 'one preserved CLI fixture'
    $report_root = Join-Path $cli[0].FullName 'Reports'
    foreach ($case in @(@('collect report.json', 0, $true), @('invalid.json', 2, $false), @('no-player.json', 3, $false))) {
        $report = Get-Content -Raw -LiteralPath (Join-Path $report_root $case[0]) | ConvertFrom-Json
        Require ($report.schema -eq 1 -and $report.exitCode -eq $case[1] -and $report.success -eq $case[2]) "report contract: $($case[0])"
        foreach ($field in @('command', 'buildId', 'profile', 'project', 'package', 'assetCount', 'cookedCount', 'cacheHitCount',
                              'graphReport', 'dependencyReport', 'stages', 'diagnostics')) {
            Require ($null -ne $report.PSObject.Properties[$field]) "report field: $($case[0])/$field"
        }
    }
    $tool = Join-Path $binaries 'AiluBuild.exe'
    Run 'help' $tool @('--help') 0
    Run 'bad-command' $tool @('not-a-command') 2
    Run 'bad-verify' $tool @('verify', '--package', (Join-Path $evidence_root 'absent-package'), '--report',
        (Join-Path $evidence_root 'verify-report.json')) 4
    $result = 'PASS'
}
finally {
    @{ schema = 1; milestone = 'S6/M0'; result = $result; checks = $checks; commands = $commands;
        limitations = @('No Editor, GUI, GPU or packaged Player launch; CPU contracts only.'); utc = [DateTime]::UtcNow.ToString('o') } |
        ConvertTo-Json -Depth 12 | Set-Content -LiteralPath (Join-Path $evidence_root 'baseline-result.json') -Encoding utf8
}
Write-Output "PASS: $($checks.Count) checks; $evidence_root"