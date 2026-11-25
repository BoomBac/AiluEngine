#requires -Version 7.2
[CmdletBinding()]
param([Parameter(Mandatory)][string] $evidence_root, [string] $dxc_path, [switch] $package)
$ErrorActionPreference = 'Stop'
$worktree = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$tool_directory = Join-Path $worktree 'Tools/AiluShaderTools'
$evidence_root = [IO.Path]::GetFullPath($evidence_root)
if (-not $evidence_root.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Use the task evidence root.' }
New-Item -ItemType Directory -Path $evidence_root -Force | Out-Null
$env:npm_config_cache = Join-Path $evidence_root 'npm-cache'
$env:npm_config_offline = 'true'
$env:npm_config_update_notifier = 'false'
if ($dxc_path) {
    $env:SHADER_TOOLS_DXC = [IO.Path]::GetFullPath($dxc_path); $env:SHADER_TOOLS_EVIDENCE = $evidence_root
    & $dxc_path --version *> (Join-Path $evidence_root 'dxc-version.log')
    & $dxc_path -help *> (Join-Path $evidence_root 'dxc-help.log')
}
& npm.cmd --prefix $tool_directory test *> (Join-Path $evidence_root 'npm-test.log')
$test_exit = $LASTEXITCODE
Get-Content (Join-Path $evidence_root 'npm-test.log')
$package_exit = $null
if ($package -and $test_exit -eq 0) {
    & npm.cmd --prefix $tool_directory run package -- --out (Join-Path $evidence_root 'ailu-shader-tools.vsix') *> (Join-Path $evidence_root 'vsix.log')
    $package_exit = $LASTEXITCODE
    Get-Content (Join-Path $evidence_root 'vsix.log')
}
@{schema = 1; worktree = $worktree; test_exit = $test_exit; package_exit = $package_exit;
    engine_build = 'N/A: TypeScript-only extension and independent tests; no C++ inputs modified'} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $evidence_root 'result.json')
if ($test_exit -ne 0) { exit $test_exit }
if ($null -ne $package_exit -and $package_exit -ne 0) { exit $package_exit }
