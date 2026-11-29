#requires -Version 7.2
[CmdletBinding()]
param(
    [string] $repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path,
    [string] $output_directory = (Join-Path 'F:\AiluEngine\TestArtifacts\player-delivery-authoring\m0' ('generator-' +
        [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss') + '-' + [guid]::NewGuid().ToString('N').Substring(0, 8))),
    [string] $expected_product_version = '0.1.0-dev',
    [switch] $compile_archive_fixture
)

$ErrorActionPreference = 'Stop'
$checks = [Collections.Generic.List[object]]::new()
$generator = Join-Path $repo 'Scripts\cmake\GenerateBuildIdentity.cmake'
$version_source = (Join-Path $repo 'Scripts\cmake\ProductVersion.cmake').Replace('\', '/')
$output_directory = [IO.Path]::GetFullPath($output_directory)
if (Test-Path -LiteralPath $output_directory) { throw 'The evidence directory must be new.' }
if (-not $output_directory.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Evidence must remain below F:\AiluEngine\TestArtifacts.'
}
[IO.Directory]::CreateDirectory($output_directory) | Out-Null

function Check([bool] $condition, [string] $name) {
    $checks.Add([ordered]@{ name = $name; passed = $condition })
    if (-not $condition) { throw "FAIL: $name" }
}

function RunGit([string] $directory, [string[]] $arguments) {
    $output = & git.exe -C $directory @arguments 2>&1
    if ($LASTEXITCODE -ne 0) { throw "git failed: $($output -join [Environment]::NewLine)" }
    return $output
}

function Generate([string] $name, [string] $source_root, [string] $component = 'Engine',
                  [string] $configuration = 'Debug', [string] $build_options = 'CXX=20,CRT=MDd,IMGUI=ON') {
    $directory = Join-Path $output_directory $name
    [IO.Directory]::CreateDirectory($directory) | Out-Null
    $source_path = $source_root.Replace('\', '/')
    $input_text = @"
include([==[$version_source]==])
set(product_version "`${AILU_PRODUCT_VERSION}")
set(version_numbers `${AILU_VERSION_MAJOR},`${AILU_VERSION_MINOR},`${AILU_VERSION_PATCH},0)
set(component [==[$component]==])
set(source_root [==[$source_path]==])
set(configuration [==[$configuration]==])
set(architecture [==[AMD64/x64/8]==])
set(compiler [==[MSVC/19.52.37025.0/v145]==])
set(build_options [==[$build_options]==])
"@
    if ($component -eq 'Player') {
        $engine_fixture = Join-Path $output_directory 'required-engine.bin'
        if (-not (Test-Path -LiteralPath $engine_fixture)) { [IO.File]::WriteAllText($engine_fixture, 'Controlled link-input bytes') }
        $input_text += "`nset(required_engine_path [==[$($engine_fixture.Replace('\', '/'))]==])`n"
    }
    $input_path = Join-Path $directory 'input.cmake'
    [IO.File]::WriteAllText($input_path, $input_text, [Text.UTF8Encoding]::new($false))
    $log = & cmake.exe "-Didentity_input=$input_path" "-Doutput_directory=$directory" -P $generator 2>&1
    [IO.File]::WriteAllLines((Join-Path $directory 'generation.log'), [string[]] @($log))
    if ($LASTEXITCODE -ne 0) { throw "Identity generation failed for $name" }
    return Get-Content -Raw -LiteralPath (Join-Path $directory 'identity.json') | ConvertFrom-Json
}

function Snapshot([string] $name) {
    $result = @{}
    foreach ($file in @('identity.json', 'BuildIdentity.cpp', 'BuildIdentity.rc')) {
        $path = Join-Path (Join-Path $output_directory $name) $file
        $result[$file] = [ordered]@{ hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash;
            ticks = (Get-Item -LiteralPath $path).LastWriteTimeUtc.Ticks }
    }
    return $result
}

function CompileArchiveFixture {
    $fixture = Join-Path $output_directory 'archive-compile-fixture'
    [IO.Directory]::CreateDirectory($fixture) | Out-Null
    foreach ($relative in @('Engine\Inc\Framework\Common\BuildIdentity.h', 'Engine\Inc\Framework\Platform\Api.h',
            'Engine\Inc\Framework\Platform\Platform.h', 'Scripts\cmake\BuildIdentity.cmake',
            'Scripts\cmake\GenerateBuildIdentity.cmake', 'Scripts\cmake\ProductVersion.cmake')) {
        $destination = Join-Path $fixture $relative
        [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($destination)) | Out-Null
        Copy-Item -LiteralPath (Join-Path $repo $relative) -Destination $destination
    }
    $cmake_source = @'
cmake_minimum_required(VERSION 4.1)
project(ArchiveBuildIdentitySmoke LANGUAGES CXX RC)
set(CMAKE_CXX_STANDARD 20)
add_executable(Engine main.cpp)
target_include_directories(Engine PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(Engine PRIVATE AILU_BUILD_DLL)
set_target_properties(Engine PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
include("${CMAKE_SOURCE_DIR}/Scripts/cmake/BuildIdentity.cmake")
ailu_add_build_identity(Engine)
'@
    $main_source = @'
#include "Framework/Common/BuildIdentity.h"
#include <cstring>
#include <iostream>

int main()
{
    const auto &identity = Ailu::GetEngineBuildIdentity();
    if (std::strcmp(identity._source_revision, "unknown") != 0 || std::strcmp(identity._source_dirty, "unknown") != 0)
        return 1;
    std::cout << identity._identity_json << '\n';
    return std::cout.good() ? 0 : 2;
}
'@
    [IO.File]::WriteAllText((Join-Path $fixture 'CMakeLists.txt'), $cmake_source, [Text.UTF8Encoding]::new($false))
    [IO.File]::WriteAllText((Join-Path $fixture 'main.cpp'), $main_source, [Text.UTF8Encoding]::new($false))
    $presets = [ordered]@{ version = 6; configurePresets = @([ordered]@{ name = 'debug'; generator = 'Visual Studio 18 2026';
        architecture = 'x64'; binaryDir = '${sourceDir}/build'; cacheVariables = @{ CMAKE_CONFIGURATION_TYPES = 'Debug' } });
        buildPresets = @(@{ name = 'build-debug'; configurePreset = 'debug'; configuration = 'Debug'; jobs = 1 }) }
    $presets | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $fixture 'CMakePresets.json') -Encoding utf8
    Push-Location $fixture
    try {
        $configure_log = & cmake.exe --preset debug 2>&1
        [IO.File]::WriteAllLines((Join-Path $fixture 'configure.log'), [string[]] @($configure_log))
        Check ($LASTEXITCODE -eq 0) 'no-Git archive fixture configures with copied production module'
        $build_log = & cmake.exe --build --preset build-debug 2>&1
        [IO.File]::WriteAllLines((Join-Path $fixture 'build-debug.log'), [string[]] @($build_log))
        Check ($LASTEXITCODE -eq 0) 'no-Git archive compiles and links real generated C++ and RC'
        $executable = Join-Path $fixture 'build\bin\Debug\Engine.exe'
        $run_output = & $executable 2>&1
        [IO.File]::WriteAllLines((Join-Path $fixture 'run.json'), [string[]] @($run_output))
        Check ($LASTEXITCODE -eq 0) 'compiled archive identity reports unknown provenance without Engine initialization'
        $compiled_identity = ($run_output -join [Environment]::NewLine) | ConvertFrom-Json
        Check ($compiled_identity.sourceRevision -eq 'unknown' -and $compiled_identity.sourceDirty -eq 'unknown' -and
            $compiled_identity.productVersion -eq $expected_product_version -and $compiled_identity.configuration -eq 'Debug') `
            'compiled no-Git identity preserves product and configuration fields'
    }
    finally {
        Pop-Location
    }
}

$failure = $null
try {
    $git_root = Join-Path $output_directory 'source-repository'
    [IO.Directory]::CreateDirectory($git_root) | Out-Null
    $null = RunGit $git_root @('init', '--quiet')
    [IO.File]::WriteAllText((Join-Path $git_root 'source.txt'), "baseline`n")
    $null = RunGit $git_root @('-c', 'core.autocrlf=false', 'add', 'source.txt')
    $null = RunGit $git_root @('-c', 'user.name=Build Identity Validation', '-c', 'user.email=validation@example.invalid',
        '-c', 'commit.gpgsign=false', 'commit', '--quiet', '-m', 'Controlled provenance fixture')
    $revision = (RunGit $git_root @('rev-parse', 'HEAD')) -join ''

    $archive = Join-Path $git_root 'archive-without-git'
    [IO.Directory]::CreateDirectory($archive) | Out-Null
    $unknown = Generate 'archive' $archive
    Check ($unknown.schema -eq 1) 'schema version is explicit'
    Check ($unknown.productVersion -eq $expected_product_version) 'single product-version source is consumed'
    Check ($unknown.component -eq 'Engine') 'component name is preserved'
    Check ($unknown.sourceRevision -eq 'unknown' -and $unknown.sourceDirty -eq 'unknown') 'archive does not inherit parent Git identity'
    Check ($unknown.configuration -eq 'Debug' -and $unknown.architecture -eq 'AMD64/x64/8' -and
        $unknown.compiler -eq 'MSVC/19.52.37025.0/v145') 'configuration, architecture and compiler are readable'
    Check ($unknown.buildId -match '^[0-9a-f]{64}$') 'identity has a deterministic metadata digest'
    Check ($unknown.requiredEngine.productVersion -eq $unknown.productVersion -and
        $unknown.requiredEngine.buildOptions -eq $unknown.buildOptions) 'required Engine constraints are distinct metadata'
    $rc = Get-Content -Raw -LiteralPath (Join-Path $output_directory 'archive\BuildIdentity.rc')
    Check ($rc.Contains('AILU_BUILD_IDENTITY RCDATA') -and $rc.Contains('FILEVERSION 0,1,0,0') -and
        $rc.Contains('VS_FF_PRERELEASE') -and $rc.Contains('VFT_DLL')) 'RC exposes static metadata and numeric prerelease version'

    $before = Snapshot 'archive'
    Start-Sleep -Milliseconds 100
    $again = Generate 'archive' $archive
    $after = Snapshot 'archive'
    foreach ($file in $before.Keys) {
        Check ($before[$file].hash -eq $after[$file].hash -and $before[$file].ticks -eq $after[$file].ticks) `
            "no-op generation preserves $file bytes and timestamp"
    }
    Check ($unknown.buildId -eq $again.buildId) 'no-op generation preserves metadata identity'
    $release = Generate 'release' $archive 'Engine' 'Release'
    Check ($release.buildId -ne $unknown.buildId -and $release.configuration -eq 'Release') 'configuration changes identity'
    $abi = Generate 'abi-option' $archive 'Engine' 'Debug' 'CXX=20,CRT=MDd,IMGUI=OFF'
    Check ($abi.buildId -ne $unknown.buildId -and $abi.requiredEngine.buildOptions -eq 'CXX=20,CRT=MDd,IMGUI=OFF') `
        'ABI option changes identity and requirements'
    $escaped_options = 'CXX=20,path=C:\compiler,define="text"'
    $escaped = Generate 'escaped' $archive 'Engine' 'Debug' $escaped_options
    Check ($escaped.buildOptions -ceq $escaped_options) 'JSON preserves backslashes and quoted compiler options'

    # The empty archive directory does not make the parent repository dirty.
    $clean = Generate 'git-clean' $git_root
    Check ($clean.sourceRevision -eq $revision -and $clean.sourceDirty -eq 'false') 'clean Git source reports actual revision and state'
    $player = Generate 'player-old' $git_root 'Player'
    Check ($player.requiredEngine.binarySha256 -eq (Get-FileHash -LiteralPath (Join-Path $output_directory 'required-engine.bin')).Hash.ToLowerInvariant()) `
        'Player identity binds the completed Engine input bytes'
    $old_player = Snapshot 'player-old'
    [IO.File]::AppendAllText((Join-Path $git_root 'source.txt'), "edited`n")
    $dirty = Generate 'git-dirty' $git_root
    Check ($dirty.sourceRevision -eq $revision -and $dirty.sourceDirty -eq 'true') 'dirty Git source retains revision and flags modified content'
    Check ($dirty.buildId -ne $clean.buildId) 'dirty provenance changes identity'
    $still_player = Snapshot 'player-old'
    foreach ($file in $old_player.Keys) {
        Check ($old_player[$file].hash -eq $still_player[$file].hash -and $old_player[$file].ticks -eq $still_player[$file].ticks) `
            "Engine regeneration leaves old Player $file unchanged"
    }
    $player_rc = Get-Content -Raw -LiteralPath (Join-Path $output_directory 'player-old\BuildIdentity.rc')
    Check ($player.component -eq 'Player' -and $player_rc.Contains('VFT_APP')) 'executable identity remains distinct from Engine DLL'
    if ($compile_archive_fixture) { CompileArchiveFixture }
}
catch {
    $failure = $_.Exception.Message
}
finally {
    $report = [ordered]@{ schema = 1; passed = ($null -eq $failure); failure = $failure; repo = $repo;
        compile_archive_fixture = [bool] $compile_archive_fixture;
        generator_sha256 = (Get-FileHash -LiteralPath $generator -Algorithm SHA256).Hash; checks = $checks.ToArray() }
    $report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $output_directory 'report.json') -Encoding utf8
}
if ($null -ne $failure) { throw $failure }
Write-Output "BuildIdentityGeneratorValidation PASS ($($checks.Count) checks): $output_directory"
