param(
    [Parameter(Mandatory = $true)][ValidatePattern('^[0-9a-fA-F]{40}$')][string]$BaselineCommit,
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$repo_root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$output_root = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_root.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must be under F:\AiluEngine\TestArtifacts\.'
}
if (Test-Path -LiteralPath $output_root) { throw 'Use a fresh OutputDirectory.' }
New-Item -ItemType Directory -Path $output_root | Out-Null
foreach ($version in @('baseline', 'current')) {
    $version_root = Join-Path $output_root $version
    $res_root = Join-Path $version_root 'Engine\Res'
    New-Item -ItemType Directory -Path $res_root | Out-Null
    foreach ($folder in @('Fonts', 'Materials', 'Meshs', 'Textures')) {
        Copy-Item -LiteralPath (Join-Path $repo_root "Engine\Res\$folder") -Destination $res_root -Recurse
    }
    Copy-Item -LiteralPath (Join-Path $repo_root 'Engine\Res\assetdb.alasset') -Destination $res_root
    $project_root = Join-Path $version_root 'project'
    New-Item -ItemType Directory -Path $project_root | Out-Null
    Copy-Item -LiteralPath (Join-Path $repo_root 'Engine\Res\ProjTemplate\empty\empty.ailuproject') `
        -Destination (Join-Path $project_root 'LightTransport.ailuproject')
    foreach ($folder in @('Assets', 'Config', 'Library', 'Intermediate', 'Saved', 'Build')) {
        New-Item -ItemType Directory -Path (Join-Path $project_root $folder) | Out-Null
    }
}
$archive_path = Join-Path $output_root 'baseline-source.zip'
& git -C $repo_root archive --format=zip "--output=$archive_path" $BaselineCommit `
    Engine/Res/Shaders Engine/Inc/Render/ShaderInterop.h Engine/Inc/Render/ShaderFeatureInterop.h
if ($LASTEXITCODE -ne 0) { throw 'Could not archive the requested baseline commit.' }
Expand-Archive -LiteralPath $archive_path -DestinationPath (Join-Path $output_root 'baseline') -Force
Copy-Item -LiteralPath (Join-Path $repo_root 'Engine\Res\Shaders') -Destination (Join-Path $output_root 'current\Engine\Res') -Recurse
$current_headers = Join-Path $output_root 'current\Engine\Inc\Render'
New-Item -ItemType Directory -Path $current_headers -Force | Out-Null
foreach ($header in @('ShaderInterop.h', 'ShaderFeatureInterop.h')) {
    Copy-Item -LiteralPath (Join-Path $repo_root "Engine\Inc\Render\$header") -Destination $current_headers
}
$hashes = @(foreach ($version in @('baseline', 'current')) {
    Get-ChildItem -LiteralPath (Join-Path $output_root "$version\Engine") -Recurse -File | ForEach-Object {
        [ordered]@{path=[IO.Path]::GetRelativePath($output_root, $_.FullName); sha256=(Get-FileHash -LiteralPath $_.FullName).Hash}
    }
})
[ordered]@{baseline_commit=$BaselineCommit; current_commit=(& git -C $repo_root rev-parse HEAD);
    scope='Git-archived shader baseline versus current checkout, identical current host/resources, fresh project caches';
    hashes=$hashes} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $output_root 'inputs.json') -Encoding utf8
Write-Output "Prepared isolated production inputs: $output_root"
