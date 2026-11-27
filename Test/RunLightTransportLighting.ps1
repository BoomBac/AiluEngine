param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$repo_root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$executable_path = (Resolve-Path -LiteralPath $Executable).Path
$output_root = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_root.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must be under F:\AiluEngine\TestArtifacts\.'
}
if (Test-Path -LiteralPath $output_root) { throw 'Use a fresh OutputDirectory to preserve earlier evidence.' }
New-Item -ItemType Directory -Path $output_root | Out-Null
$dxc_path = Join-Path $repo_root 'Engine\Ext\Packages\dxc\bin\x64\dxc.exe'
$source_path = Join-Path $PSScriptRoot 'LightTransportLightingProbe.hlsl'
$jobs = @(
    @{name='lighting'; model='cs_6_3'; entry='Main'},
    @{name='lighting-dxr'; model='lib_6_3'; entry=''},
    @{name='cube'; model='cs_6_3'; entry='CubeMain'},
    @{name='cube-cdf'; model='cs_6_3'; entry='CubeCdfMain'}
)
$compiles = @()
foreach ($job in $jobs) {
    $binary = Join-Path $output_root ($job.name + '.dxil')
    $arguments = @($source_path, '-T', $job.model, '-D', 'SHADER_DXC=1', '-Zi', '-Zss', '-Od', '-Qembed_debug', '-Fo', $binary)
    if ($job.entry) { $arguments += @('-E', $job.entry) }
    else { $arguments += @('-D', 'LIGHTING_PROBE_DXR=1') }
    & $dxc_path @arguments *> (Join-Path $output_root ($job.name + '.log'))
    $compiles += [ordered]@{name=$job.name; exit_code=$LASTEXITCODE; arguments=$arguments;
        dxil_sha256=$(if ($LASTEXITCODE -eq 0) { (Get-FileHash -LiteralPath $binary).Hash } else { $null })}
}
$run_exit = $null
if (@($compiles | Where-Object { $_.exit_code -ne 0 }).Count -eq 0) {
    & $executable_path (Join-Path $output_root 'numeric') (Join-Path $output_root 'lighting.dxil') `
        (Join-Path $output_root 'lighting-dxr.dxil') (Join-Path $output_root 'cube.dxil') (Join-Path $output_root 'cube-cdf.dxil') `
        *> (Join-Path $output_root 'numeric-run.log')
    $run_exit = $LASTEXITCODE
}
$status = if ($null -eq $run_exit -or $run_exit -notin @(0, 2)) { 'fail' } elseif ($run_exit -eq 2) { 'unsupported-dxr' } else { 'pass' }
[ordered]@{status=$status; run_exit=$run_exit; compiles=$compiles;
    source_commit=(& git -C $repo_root rev-parse HEAD); executable_sha256=(Get-FileHash -LiteralPath $executable_path).Hash;
    scope='Pure numeric Compute/DXR and native TextureCube/CDF; no AS, TraceRay or production image claim.'} |
    ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $output_root 'validation.json') -Encoding utf8
Write-Output "LightTransport lighting status=$status run=$run_exit"
if ($null -eq $run_exit) { exit 1 }
exit $run_exit
