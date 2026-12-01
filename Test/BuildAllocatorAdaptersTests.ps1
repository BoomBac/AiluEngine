param(
    [string]$ArtifactsRoot = "F:/AiluEngine/TestArtifacts/AllocatorAdapters_20261130",
    [switch]$HeaderOnly,
    [switch]$RunBenchmark,
    [switch]$RunAsan
)

$ErrorActionPreference = "Stop"
$repo_root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
$vs_root = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs_root) { throw "MSVC x64 tools not found." }
$vs_dev = Join-Path $vs_root "Common7/Tools/VsDevCmd.bat"
$environment_lines = & cmd.exe /d /s /c "`"$vs_dev`" -no_logo -arch=x64 -host_arch=x64 && set"
if ($LASTEXITCODE -ne 0) { throw "MSVC environment initialization failed." }
foreach ($line in $environment_lines) {
    if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process') }
}

$ArtifactsRoot = [IO.Path]::GetFullPath($ArtifactsRoot)
if (-not $ArtifactsRoot.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) {
    throw "ArtifactsRoot must be a task directory below F:/AiluEngine/TestArtifacts/."
}
New-Item -ItemType Directory -Force -Path $ArtifactsRoot | Out-Null
$common_sources = @(
    'Test/LinearAllocatorTestSupport.cpp',
    'Engine/Src/Framework/Common/Allocator.cpp',
    'Engine/Src/Framework/Common/LinearAllocator.cpp',
    'Engine/Src/Framework/Common/ScratchAllocator.cpp',
    'Engine/Src/Framework/Common/HeapAllocator.cpp',
    'Engine/Src/Framework/Common/LinearMemoryResource.cpp',
    'Engine/Src/Render/FrameAllocator.cpp',
    'Engine/Src/Render/FrameMemoryResource.cpp'
) | ForEach-Object { Join-Path $repo_root $_ }
$common_flags = @('/nologo', '/std:c++20', '/EHsc', '/utf-8', '/W4', '/wd4251', '/wd4819', '/DAILU_BUILD_DLL', '/DUNICODE', '/D_UNICODE',
    "/I$repo_root/Engine", "/I$repo_root/Engine/Inc", "/I$repo_root/Engine/Ext", "/I$repo_root/Engine/Ext/tracy/public")
$header_output = Join-Path $ArtifactsRoot 'headers-cxx17'
New-Item -ItemType Directory -Force -Path $header_output | Out-Null
Push-Location $header_output
try {
    & cl.exe /nologo /std:c++17 /EHsc /utf-8 /c "/I$repo_root/Engine/Inc" (Join-Path $repo_root 'Test/AllocatorAdaptersHeaderSmoke.cpp') 2>&1 |
        Tee-Object -FilePath (Join-Path $header_output 'build.log')
    if ($LASTEXITCODE -ne 0) { throw 'C++17 lightweight header compilation failed.' }
}
finally { Pop-Location }
if ($HeaderOnly) { exit 0 }
$modes = @('debug', 'optimized')
if ($RunAsan) { $modes += 'asan' }
foreach ($mode in $modes) {
    $output = Join-Path $ArtifactsRoot $mode
    New-Item -ItemType Directory -Force -Path $output | Out-Null
    $flags = if ($mode -eq 'debug') { @('/Od', '/Zi', '/MDd', '/D_DEBUG') } else { @('/O2', '/MD', '/DNDEBUG') }
    if ($mode -eq 'asan') { $flags += @('/Zi', '/fsanitize=address') }
    Push-Location $output
    try {
        & cl.exe @common_flags @flags (Join-Path $repo_root 'Test/AllocatorAdaptersSmoke.cpp') @common_sources "/Fe$output/AllocatorAdaptersSmoke.exe" `
            /link /INCREMENTAL:NO 2>&1 | Tee-Object -FilePath (Join-Path $output 'build.log')
        if ($LASTEXITCODE -ne 0) { throw "$mode adapter smoke compilation failed." }
        & (Join-Path $output 'AllocatorAdaptersSmoke.exe') 2>&1 | Tee-Object -FilePath (Join-Path $output 'smoke.log')
        if ($LASTEXITCODE -ne 0) { throw "$mode adapter smoke failed." }
        if ($mode -eq 'optimized' -and $RunBenchmark) {
            & cl.exe @common_flags @flags (Join-Path $repo_root 'Test/AllocatorAdaptersBenchmark.cpp') @common_sources `
                "/Fe$output/AllocatorAdaptersBenchmark.exe" /link /INCREMENTAL:NO 2>&1 | Tee-Object -FilePath (Join-Path $output 'benchmark-build.log')
            if ($LASTEXITCODE -ne 0) { throw 'Optimized benchmark compilation failed.' }
            & (Join-Path $output 'AllocatorAdaptersBenchmark.exe') (Join-Path $output 'benchmark.csv') 2>&1 |
                Tee-Object -FilePath (Join-Path $output 'benchmark.log')
            if ($LASTEXITCODE -ne 0) { throw 'Optimized benchmark failed.' }
        }
    }
    finally { Pop-Location }
}
