param(
    [Parameter(Mandatory = $true)][string]$BaselineShaderRoot,
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$repo_root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$baseline_root = (Resolve-Path -LiteralPath $BaselineShaderRoot).Path
$current_root = Join-Path $repo_root 'Engine\Res\Shaders\hlsl'
$output_root = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_root.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must be a task directory under F:\AiluEngine\TestArtifacts\.'
}
New-Item -ItemType Directory -Path $output_root -Force | Out-Null
$dxc_path = Join-Path $repo_root 'Engine\Ext\Packages\dxc\bin\x64\dxc.exe'
$keywords = @('PATH_TRACER_MNEE', 'PATH_TRACER_POWER_LIGHT_SAMPLING', 'PATH_TRACER_OIDN_GUIDES')
$results = @()
foreach ($backend in @('compute', 'dxr')) {
    foreach ($variant in 0..7) {
        $name = "$backend-$variant"
        $hashes = @{}
        $exit_codes = @{}
        foreach ($version in @('baseline', 'current')) {
            $shader_root = if ($version -eq 'baseline') { $baseline_root } else { $current_root }
            $path_root = Join-Path $shader_root 'ray_trace\PathTrace'
            $source = Join-Path $path_root $(if ($backend -eq 'compute') { 'raytrace_gi.hlsl' } else { 'Raytracing.hlsl' })
            $binary = Join-Path $output_root "$name-$version.dxil"
            $arguments = @($source, '-T', $(if ($backend -eq 'compute') { 'cs_6_1' } else { 'lib_6_3' }),
                '-D', 'SHADER_DXC=1', '-I', $path_root, '-I', $current_root,
                '-I', (Join-Path $current_root 'ray_trace'), '-I', (Join-Path $current_root 'ray_trace\PathTrace'),
                '-O3', '-Qstrip_debug', '-Qstrip_reflect', '-Fo', $binary)
            if ($backend -eq 'compute') { $arguments += @('-E', 'PrimaryRay') }
            else { $arguments += @('-D', 'AL_SHADER_INTEROP_CBUFFER_AS_STRUCT=1') }
            foreach ($index in 0..2) {
                if (($variant -band (1 -shl $index)) -ne 0) { $arguments += @('-D', ($keywords[$index] + '=1')) }
            }
            & $dxc_path @arguments *> (Join-Path $output_root "$name-$version.log")
            $exit_codes[$version] = $LASTEXITCODE
            $hashes[$version] = if ($LASTEXITCODE -eq 0) { (Get-FileHash -LiteralPath $binary -Algorithm SHA256).Hash } else { $null }
        }
        $identical = $exit_codes.baseline -eq 0 -and $exit_codes.current -eq 0 -and $hashes.baseline -eq $hashes.current
        $results += [ordered]@{backend=$backend; variant=$variant; exit_codes=$exit_codes; hashes=$hashes; byte_identical=$identical}
        Write-Output "$name baseline=$($exit_codes.baseline) current=$($exit_codes.current) byte_identical=$identical"
    }
}
[ordered]@{baseline_root=$baseline_root; current_root=$current_root; dxc_version=(& $dxc_path --version | Out-String).Trim();
    scope='Optimized stripped DXIL comparison. Equal binaries prove the compared compiled programs match; this is not GPU image or supported-DXR execution evidence.';
    variants=$results} | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $output_root 'path-regression.json') -Encoding utf8
if (@($results | Where-Object { $_.exit_codes.baseline -ne 0 -or $_.exit_codes.current -ne 0 }).Count -ne 0) { exit 1 }
if (@($results | Where-Object { -not $_.byte_identical }).Count -ne 0) { exit 2 }
