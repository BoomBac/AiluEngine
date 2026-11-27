#requires -Version 7.2
param([Parameter(Mandatory)][string] $worktree, [Parameter(Mandatory)][string] $build_root,
    [Parameter(Mandatory)][string] $binary_root, [Parameter(Mandatory)][string] $offline_source,
    [Parameter(Mandatory)][string] $fallback_packages)
$ErrorActionPreference = 'Stop'
foreach ($item in @(@('Test/ReleaseTools/ReleaseToolsTests.csproj','release-tests'), @('Tools/ReleaseTools/ReleaseTools.csproj','release-tool'),
                    @('Tools/AiluBuildUI/AiluBuildUI.csproj','ui'))) {
    & dotnet build (Join-Path $worktree $item[0]) -c Debug --source $offline_source "-p:RestoreFallbackFolders=$fallback_packages" `
        '-p:NuGetAudit=false' '-p:UseSharedCompilation=false' "-p:BaseIntermediateOutputPath=$build_root/$($item[1])-obj/" `
        "-p:OutputPath=$binary_root/$($item[1])/" '-nodeReuse:false'
    if ($LASTEXITCODE -ne 0) { throw "Failed: $($item[0])" }
}