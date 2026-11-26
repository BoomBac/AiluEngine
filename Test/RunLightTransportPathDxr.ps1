param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [Parameter(Mandatory = $true)][string]$ProbeDirectory,
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$repo_root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$output_root = [System.IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_root.StartsWith('F:\AiluEngine\TestArtifacts\', [System.StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must be under F:\AiluEngine\TestArtifacts\.'
}
if (Test-Path -LiteralPath $output_root) { throw 'Use a fresh OutputDirectory to preserve earlier evidence.' }
$executable_path = (Resolve-Path -LiteralPath $Executable).Path
$probe_path = (Resolve-Path -LiteralPath (Join-Path $ProbeDirectory 'light_transport_path_probe.ashader')).Path
New-Item -ItemType Directory -Path $output_root | Out-Null
Copy-Item -LiteralPath $probe_path -Destination (Join-Path $output_root 'light_transport_path_probe.ashader')
$dxc_path = Join-Path $repo_root 'Engine\Ext\Packages\dxc\bin\x64\dxc.exe'
$source_path = Join-Path $PSScriptRoot 'LightTransportPathProbe.hlsl'
$dxil_path = Join-Path $output_root 'light_transport_path_dxr.dxil'
$arguments = @($source_path, '-T', 'lib_6_3', '-D', 'LT_PROBE_DXR=1', '-D', 'SHADER_DXC=1',
    '-I', (Join-Path $repo_root 'Engine\Res\Shaders'), '-Zi', '-Zss', '-Od', '-Qembed_debug', '-Fo', $dxil_path)
& $dxc_path @arguments *> (Join-Path $output_root 'dxr-compile.log')
$compile_exit = $LASTEXITCODE
$run_exit = $null
if ($compile_exit -eq 0) {
    & $executable_path $output_root '--dxr' *> (Join-Path $output_root 'numeric-run.log')
    $run_exit = $LASTEXITCODE
}
$manifest = [ordered]@{
    status = $(if ($compile_exit -ne 0 -or ($null -ne $run_exit -and $run_exit -notin @(0, 2))) { 'fail' }
        elseif ($run_exit -eq 2) { 'unsupported' } else { 'pass' })
    compile_exit = $compile_exit
    run_exit = $run_exit
    arguments = $arguments
    source_commit = (& git -C $repo_root rev-parse HEAD)
    executable_sha256 = (Get-FileHash -LiteralPath $executable_path -Algorithm SHA256).Hash
    compute_package_sha256 = (Get-FileHash -LiteralPath $probe_path -Algorithm SHA256).Hash
    dxr_dxil_sha256 = $(if ($compile_exit -eq 0) { (Get-FileHash -LiteralPath $dxil_path -Algorithm SHA256).Hash } else { $null })
    source_hashes = @(@(Get-Item -LiteralPath $source_path) +
        @(Get-ChildItem -LiteralPath (Join-Path $repo_root 'Engine\Res\Shaders\hlsl\light_transport') -File) | ForEach-Object {
            [ordered]@{path = $_.FullName; sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash}
        })
    scope = 'Fixed packed scene, same CPU oracle and shared integrators; production DXR images and OIDN are separate gates.'
}
$manifest | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $output_root 'validation.json') -Encoding utf8
Write-Output "LightTransport DXR status=$($manifest.status) compile=$compile_exit run=$run_exit"
if ($compile_exit -ne 0) { exit 1 }
exit $run_exit
