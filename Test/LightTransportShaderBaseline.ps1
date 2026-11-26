param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [switch]$IncludeConsumers
)

$ErrorActionPreference = 'Stop'
$repo_root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$output_root = [System.IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_root.StartsWith('F:\AiluEngine\TestArtifacts\', [System.StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must be a task directory under F:\AiluEngine\TestArtifacts\.'
}
New-Item -ItemType Directory -Path $output_root -Force | Out-Null
$dxc_path = Join-Path $repo_root 'Engine\Ext\Packages\dxc\bin\x64\dxc.exe'
$shader_root = Join-Path $repo_root 'Engine\Res\Shaders\hlsl'
$path_root = Join-Path $shader_root 'ray_trace\PathTrace'
$keywords = @('PATH_TRACER_MNEE', 'PATH_TRACER_POWER_LIGHT_SAMPLING', 'PATH_TRACER_OIDN_GUIDES')
$results = @()
foreach ($backend in @('compute', 'dxr')) {
    foreach ($variant in 0..7) {
        $name = "$backend-$variant"
        $source_path = Join-Path $path_root $(if ($backend -eq 'compute') { 'raytrace_gi.hlsl' } else { 'Raytracing.hlsl' })
        $arguments = @($source_path, '-T', $(if ($backend -eq 'compute') { 'cs_6_1' } else { 'lib_6_3' }),
            '-D', 'SHADER_DXC=1', '-I', $path_root, '-Zi', '-Zss', '-Od', '-Qembed_debug', '-Fo', (Join-Path $output_root "$name.dxil"))
        if ($backend -eq 'compute') { $arguments += @('-E', 'PrimaryRay') }
        else { $arguments += @('-D', 'AL_SHADER_INTEROP_CBUFFER_AS_STRUCT=1') }
        $enabled_keywords = @()
        foreach ($index in 0..2) {
            if (($variant -band (1 -shl $index)) -ne 0) {
                $enabled_keywords += $keywords[$index]
                $arguments += @('-D', ($keywords[$index] + '=1'))
            }
        }
        & $dxc_path @arguments *> (Join-Path $output_root "$name.log")
        $compile_exit = $LASTEXITCODE
        $results += [ordered]@{ backend = $backend; variant = $variant; keywords = $enabled_keywords;
            exit_code = $compile_exit; arguments = $arguments;
            dxil_sha256 = $(if ($compile_exit -eq 0) { (Get-FileHash -LiteralPath (Join-Path $output_root "$name.dxil") -Algorithm SHA256).Hash } else { $null }) }
        Write-Output "$name exit=$compile_exit"
    }
}
if ($IncludeConsumers) {
    $consumers = @(
        @{name='rtxdi'; source='ray_trace/RTXDI/rtxdi_main.hlsl'; entry='RayGen'; model='cs_6_1'; defines=@()},
        @{name='ddgi-software'; source='ray_trace/ddgi.hlsl'; entry='ProbeTrace'; model='cs_6_1'; defines=@()},
        @{name='ddgi-inline'; source='ray_trace/ddgi.hlsl'; entry='ProbeTrace'; model='cs_6_5'; defines=@('AL_RAY_QUERY_DXR_INLINE=1')},
        @{name='forward-vs'; source='forwardlit.hlsl'; entry='ForwardVSMain'; model='vs_6_0'; defines=@()},
        @{name='forward-ps'; source='forwardlit.hlsl'; entry='ForwardPSMain'; model='ps_6_0'; defines=@()}
    )
    foreach ($consumer in $consumers) {
        $name = $consumer.name
        $source_path = Join-Path $shader_root $consumer.source
        $arguments = @($source_path, '-E', $consumer.entry, '-T', $consumer.model, '-D', 'SHADER_DXC=1',
            '-I', (Split-Path -Parent $source_path), '-Zi', '-Zss', '-Od', '-Qembed_debug', '-Fo', (Join-Path $output_root "$name.dxil"))
        foreach ($define in $consumer.defines) { $arguments += @('-D', $define) }
        & $dxc_path @arguments *> (Join-Path $output_root "$name.log")
        $compile_exit = $LASTEXITCODE
        $results += [ordered]@{backend=$name; variant=0; keywords=$consumer.defines; exit_code=$compile_exit; arguments=$arguments;
            dxil_sha256=$(if ($compile_exit -eq 0) { (Get-FileHash -LiteralPath (Join-Path $output_root "$name.dxil") -Algorithm SHA256).Hash } else { $null })}
        Write-Output "$name exit=$compile_exit"
    }
}
$source_hashes = @(Get-ChildItem -LiteralPath $shader_root -Recurse -File | ForEach-Object {
    [ordered]@{ path = [System.IO.Path]::GetRelativePath($repo_root, $_.FullName); sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash }
})
$manifest = [ordered]@{ source_commit = (& git -C $repo_root rev-parse HEAD); dxc_version = (& $dxc_path --version | Out-String).Trim();
    scope = 'Offline DXIL compilation only; no GPU dispatch, image baseline, numerical comparison or package validation.';
    variants = $results; source_hashes = $source_hashes }
$manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $output_root 'shader-baseline.json') -Encoding utf8
if (@($results | Where-Object { $_.exit_code -ne 0 }).Count -ne 0) { exit 1 }
