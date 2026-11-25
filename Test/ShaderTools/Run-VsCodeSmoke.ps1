#requires -Version 7.2
[CmdletBinding()]
param([Parameter(Mandatory)][string] $evidence_root, [Parameter(Mandatory)][string] $vsix,
    [Parameter(Mandatory)][string] $code_exe, [Parameter(Mandatory)][string] $dxc_path)
$ErrorActionPreference = 'Stop'
$worktree = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$evidence_root = [IO.Path]::GetFullPath($evidence_root)
if (Test-Path -LiteralPath $evidence_root) { throw 'Use a new VSCode evidence directory.' }
if (-not $evidence_root.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Use task TestArtifacts.' }
foreach ($directory in @('workspace/.vscode', 'user-data/User', 'extensions', 'cache', 'generated')) {
    New-Item -ItemType Directory -Path (Join-Path $evidence_root $directory) -Force | Out-Null
}
@{
    'update.mode' = 'none'; 'extensions.autoUpdate' = $false; 'extensions.autoCheckUpdates' = $false; 'telemetry.telemetryLevel' = 'off';
    'workbench.startupEditor' = 'none'; 'security.workspace.trust.enabled' = $false; 'extensions.ignoreRecommendations' = $true
} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $evidence_root 'user-data/User/settings.json')
@{
    'ailuShader.dxcPath' = $dxc_path; 'ailuShader.compilerOutputDirectory' = Join-Path $evidence_root 'generated';
    'ailuShader.includeDirectories' = @((Join-Path $evidence_root 'workspace')); 'ailuShader.compileDefines' = @();
    'ailuShader.compileProfiles' = @{vertex = 'vs_6_6'; pixel = 'ps_6_6'}; 'ailuShader.lintSeverity' = 'hint'
} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $evidence_root 'workspace/.vscode/settings.json')
@'
//info bein
//pass begin::
//name: Main
//vert: IncludedVS
//pixel: PSMain
//multi_compile _ FOG
//Cull: none
//pass end::
//pass begin::
//name: Main
//vert: IncludedVS
//pass end::
//info end
#include "entry.hlsli"
float4 PSMain():SV_Target{return 1;}
'@ | Set-Content -LiteralPath (Join-Path $evidence_root 'workspace/smoke.hlsl')
'float4 IncludedVS(float4 p:POSITION):SV_Position{return p;}' | Set-Content -LiteralPath (Join-Path $evidence_root 'workspace/entry.hlsli')
[IO.File]::WriteAllBytes((Join-Path $evidence_root 'cache/fixture.cache'), [byte[]]@(1,2,3,4))
$env:SHADER_TOOLS_VSCODE_EVIDENCE = $evidence_root
$env:SHADER_TOOLS_EXPECTED_EXTENSION_JS = Join-Path $worktree 'Tools/AiluShaderTools/out/src/extension.js'
foreach ($name in @('VSCODE_IPC_HOOK_CLI', 'VSCODE_PORTABLE', 'ELECTRON_RUN_AS_NODE')) { Remove-Item -LiteralPath "Env:$name" -ErrorAction SilentlyContinue }
$code_directory = Split-Path -Parent $code_exe
$cli = Join-Path $code_directory 'bin/code-insiders.cmd'
if (-not (Test-Path -LiteralPath $cli)) { $cli = Join-Path $code_directory 'bin/code.cmd' }
$private_args = @('--user-data-dir', (Join-Path $evidence_root 'user-data'), '--extensions-dir', (Join-Path $evidence_root 'extensions'))
& $cli @private_args --install-extension $vsix --force --do-not-sync *> (Join-Path $evidence_root 'install.log')
if ($LASTEXITCODE -ne 0) { throw 'Private VSIX installation failed; see install.log.' }
& $cli @private_args --list-extensions --show-versions *> (Join-Path $evidence_root 'installed.log')
Get-Content -LiteralPath (Join-Path $evidence_root 'installed.log')
$start_info = [Diagnostics.ProcessStartInfo]::new($code_exe)
$start_info.UseShellExecute = $false; $start_info.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
$start_info.RedirectStandardOutput = $true; $start_info.RedirectStandardError = $true
$start_info.WorkingDirectory = Join-Path $evidence_root 'workspace'
foreach ($argument in @($private_args) + @('--new-window', '--skip-welcome', '--skip-release-notes', '--disable-workspace-trust', '--disable-gpu',
    "--extensionDevelopmentPath=$(Join-Path $PSScriptRoot 'VsCodeHarness')", "--extensionTestsPath=$(Join-Path $worktree 'Tools/AiluShaderTools/out/test/extension_host.test.js')",
    (Join-Path $evidence_root 'workspace'))) { $start_info.ArgumentList.Add($argument) }
$process = [Diagnostics.Process]::Start($start_info)
$stdout = $process.StandardOutput.ReadToEndAsync(); $stderr = $process.StandardError.ReadToEndAsync()
try {
    if (-not $process.WaitForExit(180000)) { $process.Kill($true); $process.WaitForExit(); throw 'Owned VSCode extension-host smoke timed out.' }
    $stdout.GetAwaiter().GetResult() | Set-Content -LiteralPath (Join-Path $evidence_root 'vscode-stdout.log')
    $stderr.GetAwaiter().GetResult() | Set-Content -LiteralPath (Join-Path $evidence_root 'vscode-stderr.log')
    if ($process.ExitCode -ne 0) { throw "VSCode smoke failed (exit $($process.ExitCode)); see logs." }
    $report = Get-Content -LiteralPath (Join-Path $evidence_root 'extension-host-result.json') -Raw | ConvertFrom-Json
    if ($report.status -ne 'PASS') { throw 'Extension host did not report PASS.' }
    $report | ConvertTo-Json -Depth 5
    & $cli @private_args --uninstall-extension ailu.ailu-shader-tools *> (Join-Path $evidence_root 'uninstall.log')
    if ($LASTEXITCODE -ne 0) { throw 'Private VSIX uninstall failed.' }
    & $cli @private_args --list-extensions *> (Join-Path $evidence_root 'after-uninstall.log')
    if ((Get-Content -LiteralPath (Join-Path $evidence_root 'after-uninstall.log')) -match '^ailu\.ailu-shader-tools$') { throw 'VSIX remains after uninstall.' }
} finally {
    if (-not $process.HasExited) { $process.Kill($true); $process.WaitForExit() }
    $process.Dispose()
}
