param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$VisualStudio,
    [string]$Repository = (Resolve-Path "$PSScriptRoot/../..").Path,
    [string]$ReuseDirectory
)
$ErrorActionPreference = 'Stop'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $VisualStudio) {
    $environment_record = Get-Content "$OutputDirectory/environment.json" -Raw | ConvertFrom-Json
    $VisualStudio = $environment_record.generator_instance
}
if (-not (Test-Path "$VisualStudio/MSBuild/Current/Bin/MSBuild.exe")) { throw 'Visual Studio MSBuild was not found.' }
$tool_sources = @()
foreach ($source in (Get-ChildItem -LiteralPath $PSScriptRoot -Recurse -File)) {
    $relative = [IO.Path]::GetRelativePath($PSScriptRoot, $source.FullName)
    if ($relative -match '(^|[\\/])(bin|obj|__pycache__)([\\/]|$)') { continue }
    $destination = Join-Path "$OutputDirectory/tool-source" $relative
    New-Item -ItemType Directory -Force ([IO.Path]::GetDirectoryName($destination)) | Out-Null
    Copy-Item -LiteralPath $source.FullName -Destination $destination
    $tool_sources += [ordered]@{ path=$relative; sha256=(Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash }
}
$tool_sources | ConvertTo-Json -Depth 4 | Set-Content "$OutputDirectory/tool-source-manifest.json"
$sample_root = "$OutputDirectory/cpp-build-insights-samples"
$sample_names = @('TopHeaders', 'RecursiveTemplateInspector', 'BottleneckCompileFinder', 'LongCodeGenFinder', 'FunctionBottlenecks')
if ($ReuseDirectory) {
    $ReuseDirectory = (Resolve-Path -LiteralPath $ReuseDirectory).Path
    if ($ReuseDirectory.TrimEnd('/','\') -ieq $OutputDirectory.TrimEnd('/','\')) { throw 'Reuse source and destination must differ.' }
    $reuse_directories = @('analyzers', 'dotnet-artifacts/bin/BinlogExport/release')
    $required_files = @('analyzers/ExportInsights.exe', 'dotnet-artifacts/bin/BinlogExport/release/BinlogExport.dll', 'samples-commit.txt')
    foreach ($sample in $sample_names) {
        $reuse_directories += "cpp-build-insights-samples/out/x64/Release/$sample"
        $required_files += "cpp-build-insights-samples/out/x64/Release/$sample/$sample.exe"
    }
    foreach ($file in $required_files) {
        if (-not (Test-Path -LiteralPath "$ReuseDirectory/$file")) { throw "Missing cached analyzer: $file" }
    }
    $copied_files = @()
    foreach ($directory in $reuse_directories) {
        $destination = "$OutputDirectory/$directory"
        New-Item -ItemType Directory -Force -Path $destination | Out-Null
        foreach ($file in (Get-ChildItem -LiteralPath "$ReuseDirectory/$directory" -File)) {
            $target_file = Join-Path $destination $file.Name
            Copy-Item -LiteralPath $file.FullName -Destination $target_file
            $source_hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
            $target_hash = (Get-FileHash -LiteralPath $target_file -Algorithm SHA256).Hash
            if ($source_hash -ne $target_hash) { throw "Analyzer copy hash mismatch: $target_file" }
            $copied_files += [ordered]@{ path="$directory/$($file.Name)"; sha256=$target_hash }
        }
    }
    Copy-Item -LiteralPath "$ReuseDirectory/samples-commit.txt" -Destination "$OutputDirectory/samples-commit.txt"
    [ordered]@{ source=$ReuseDirectory; samples_commit=(Get-Content "$OutputDirectory/samples-commit.txt" -Raw).Trim();
        files=$copied_files; rebuilt=$false } | ConvertTo-Json -Depth 5 | Set-Content "$OutputDirectory/reused-analyzers.json"
    Write-Output 'Reused cached analyzers and verified copied file SHA-256 values; no analyzer build was run.'
    return
}
if (-not (Test-Path "$sample_root/.git")) {
    git clone --depth 1 https://github.com/microsoft/cpp-build-insights-samples.git $sample_root
    if ($LASTEXITCODE -ne 0) { throw 'Official sample clone failed.' }
}
git -C $sample_root rev-parse HEAD | Set-Content "$OutputDirectory/samples-commit.txt"
$package = "$sample_root/packages/Microsoft.Cpp.BuildInsights.1.4.2"
if (-not (Test-Path "$package/build/native/inc/CppBuildInsights.hpp")) {
    Invoke-WebRequest 'https://api.nuget.org/v3-flatcontainer/microsoft.cpp.buildinsights/1.4.2/microsoft.cpp.buildinsights.1.4.2.nupkg' -OutFile "$OutputDirectory/buildinsights.zip"
    Expand-Archive "$OutputDirectory/buildinsights.zip" $package -Force
}
$msbuild = "$VisualStudio/MSBuild/Current/Bin/MSBuild.exe"
foreach ($sample in $sample_names) {
    & $msbuild "$sample_root/$sample/$sample.vcxproj" /t:Build /p:Configuration=Release /p:Platform=x64 "/p:SolutionDir=$sample_root/" /nologo *> "$OutputDirectory/build-$sample.log"
    if ($LASTEXITCODE -ne 0) { throw "Build failed: $sample; see log." }
}
$native = "$package/build/native"
$export_project = @"
<Project DefaultTargets="Build" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup Label="ProjectConfigurations"><ProjectConfiguration Include="Release|x64"><Configuration>Release</Configuration><Platform>x64</Platform></ProjectConfiguration></ItemGroup>
  <PropertyGroup Label="Globals"><WindowsTargetPlatformVersion>10.0</WindowsTargetPlatformVersion></PropertyGroup>
  <Import Project="`$(VCTargetsPath)/Microsoft.Cpp.Default.props" />
  <PropertyGroup Label="Configuration"><ConfigurationType>Application</ConfigurationType><PlatformToolset>v145</PlatformToolset></PropertyGroup>
  <Import Project="`$(VCTargetsPath)/Microsoft.Cpp.props" />
  <PropertyGroup><OutDir>$OutputDirectory/analyzers/</OutDir><IntDir>$OutputDirectory/analyzer-obj/</IntDir><TargetName>ExportInsights</TargetName></PropertyGroup>
  <ItemDefinitionGroup><ClCompile><LanguageStandard>stdcpp17</LanguageStandard><AdditionalIncludeDirectories>$native/inc</AdditionalIncludeDirectories><AdditionalOptions>/utf-8</AdditionalOptions></ClCompile></ItemDefinitionGroup>
  <ItemGroup><ClCompile Include="$Repository/Tools/BuildDiagnostics/ExportInsights.cpp" /></ItemGroup>
  <Import Project="`$(VCTargetsPath)/Microsoft.Cpp.targets" />
  <Import Project="$native/Microsoft.Cpp.BuildInsights.targets" />
</Project>
"@
$export_project | Set-Content "$OutputDirectory/ExportInsights.vcxproj"
& $msbuild "$OutputDirectory/ExportInsights.vcxproj" /t:Build /p:Configuration=Release /p:Platform=x64 /nologo *> "$OutputDirectory/build-ExportInsights.log"
if ($LASTEXITCODE -ne 0) { throw 'SDK exporter build failed; see log.' }
& dotnet build "$PSScriptRoot/BinlogExport/BinlogExport.csproj" --artifacts-path "$OutputDirectory/dotnet-artifacts" --configuration Release *> "$OutputDirectory/build-BinlogExport.log"
if ($LASTEXITCODE -ne 0) { throw 'Binlog exporter build failed; see log.' }
