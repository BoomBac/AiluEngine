# CPU-only baseline evidence. Intentional fixture exit1 means four RED cases were reproduced.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidatePattern('^[0-9a-fA-F]{40}$')][string]$Revision = '17ace692e590b3c982005f475f66cbe7621e4f8e',
    [string]$VcVars = 'D:\VS2026\VC\Auxiliary\Build\vcvars64.bat'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
$artifact_root = [IO.Path]::GetFullPath('F:\AiluEngine\TestArtifacts') + [IO.Path]::DirectorySeparatorChar
if (-not $output_path.StartsWith($artifact_root, [StringComparison]::OrdinalIgnoreCase)) { throw 'Output must be under F:/AiluEngine/TestArtifacts.' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh output directory.' }
if (-not (Test-Path -LiteralPath $VcVars)) { throw 'Pass the installed MSVC vcvars64.bat path with -VcVars.' }
New-Item -ItemType Directory -Path $output_path | Out-Null
foreach ($dir in @('include/RHI/DX12', 'include/Framework/Core/Containers', 'include/Framework/Common', 'source')) {
    New-Item -ItemType Directory -Path (Join-Path $output_path $dir) | Out-Null
}
$files = @{
    'Engine/Inc/RHI/DX12/Page.h' = 'include/RHI/DX12/Page.h'
    'Engine/Src/RHI/DX12/Page.cpp' = 'source/Page.cpp'
    'Engine/Inc/Framework/Core/Containers/Queue.h' = 'include/Framework/Core/Containers/Queue.h'
    'Engine/Inc/Framework/Common/NonCopyable.h' = 'include/Framework/Common/NonCopyable.h'
    'Engine/Src/RHI/DX12/GPUResourceManager.cpp' = 'source/GPUResourceManager.cpp'
    'Engine/Inc/RHI/DX12/GPUResourceManager.h' = 'source/GPUResourceManager.h'
}
$source_hashes = foreach ($entry in $files.GetEnumerator()) {
    $start_info = [Diagnostics.ProcessStartInfo]::new('git')
    $start_info.UseShellExecute = $false
    $start_info.RedirectStandardOutput = $true
    foreach ($arg in @('-C', $repo, 'show', ($Revision + ':' + $entry.Key))) { $start_info.ArgumentList.Add($arg) }
    $process = [Diagnostics.Process]::Start($start_info)
    $destination = Join-Path $output_path $entry.Value
    $stream = [IO.File]::Create($destination)
    try { $process.StandardOutput.BaseStream.CopyTo($stream) } finally { $stream.Dispose() }
    $process.WaitForExit()
    if ($process.ExitCode -ne 0) { throw ('git show failed: ' + $entry.Key) }
    $process.Dispose()
    @{Path=$entry.Key; Snapshot=$entry.Value; SHA256=(Get-FileHash -LiteralPath $destination).Hash}
}
$minimal_header = "#pragma once`n#include <cstdint>`nnamespace Ailu { using u16 = std::uint16_t; using u32 = std::uint32_t; using u64 = std::uint64_t; using i64 = std::int64_t; }`n"
$minimal_header | Set-Content -LiteralPath (Join-Path $output_path 'include/Framework/Core/CoreMinimal.h') -Encoding utf8
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'GpuMemoryAllocatorBaselineRed.cpp') -Destination (Join-Path $output_path 'source/PageRed.cpp')
$manager = Get-Content -Raw -LiteralPath (Join-Path $output_path 'source/GPUResourceManager.cpp')
$manager_header = Get-Content -Raw -LiteralPath (Join-Path $output_path 'source/GPUResourceManager.h')
if ($manager -notmatch '_page_free_space_lut\[type\]\.lower_bound\(size\)' -or $manager -notmatch 'page_it = AddNewPage\(type\);' -or
    $manager -notmatch 'i64 offset = page.Allocate\(size\);' -or $manager_header -notmatch 'kPerPageSize = 2097152u') {
    throw 'Frozen manager policy changed; review the model.'
}
$compile_command = '"' + $VcVars + '" >nul && cl /nologo /std:c++20 /EHsc /W4 /utf-8 /I "' + $output_path + '\include" "' +
    $output_path + '\source\Page.cpp" "' + $output_path + '\source\PageRed.cpp" /Fo"' + $output_path + '\\" /Fe"' +
    $output_path + '\PageRed.exe" /link /INCREMENTAL:NO'
$compile_command | Set-Content -LiteralPath (Join-Path $output_path 'compile-command.txt') -Encoding utf8
& cmd /d /c $compile_command 2>&1 | Tee-Object -FilePath (Join-Path $output_path 'compile.log')
if ($LASTEXITCODE -ne 0) { throw 'Compile failed' }
& (Join-Path $output_path 'PageRed.exe') | Tee-Object -FilePath (Join-Path $output_path 'results.jsonl')
$fixture_exit = $LASTEXITCODE
$records = @(Get-Content -LiteralPath (Join-Path $output_path 'results.jsonl') | ForEach-Object { $_ | ConvertFrom-Json })
@{Revision=$Revision; FixtureExitCode=$fixture_exit; ExpectedFixtureExitCode=1; Sources=@($source_hashes); Records=$records;
    FixtureSHA256=(Get-FileHash -LiteralPath (Join-Path $output_path 'source/PageRed.cpp')).Hash;
    ExecutableSHA256=(Get-FileHash -LiteralPath (Join-Path $output_path 'PageRed.exe')).Hash;
    Scope='CPU only. Original Page.cpp; CoreMinimal integer aliases stub. Manager selection is a source-checked policy model, not a GPU repro.'} |
    ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $output_path 'run-summary.json') -Encoding utf8
if ($fixture_exit -ne 1 -or $records.Count -ne 4 -or @($records | Where-Object { -not $_.red_reproduced }).Count) {
    throw 'Expected four reproduced RED cases and intentional fixture exit1.'
}
Write-Output 'FOUR_RED_CASES_REPRODUCED=4 EXPECTED_RED_EXIT=1'
exit 0
