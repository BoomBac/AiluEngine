param(
    [string]$Repository = (Resolve-Path "$PSScriptRoot/../..").Path,
    [string]$OutputDirectory = ("F:/AiluEngine/TestArtifacts/CompileDiagnosis-" + (Get-Date -Format 'yyyyMMdd-HHmmss')),
    [string]$Vcperf,
    [string]$Python = 'python'
)
$ErrorActionPreference = 'Stop'
& $Python --version | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'A working Python interpreter is required; pass -Python with its executable path.' }
$artifact_root = [IO.Path]::GetFullPath('F:/AiluEngine/TestArtifacts').TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $OutputDirectory.StartsWith($artifact_root, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Compile capture output must be a task directory under F:/AiluEngine/TestArtifacts.'
}
if ((Test-Path "$OutputDirectory/capture.json") -or (Test-Path "$OutputDirectory/raw.etl") -or (Test-Path "$OutputDirectory/build.binlog")) {
    throw 'Use a fresh output directory.'
}
New-Item -ItemType Directory -Force $OutputDirectory | Out-Null
$OutputDirectory = (Resolve-Path $OutputDirectory).Path
$presets = Get-Content "$Repository/CMakePresets.json" -Raw | ConvertFrom-Json
$build_preset = $presets.buildPresets | Where-Object name -eq 'build-debug'
$configure_preset = $presets.configurePresets | Where-Object name -eq $build_preset.configurePreset
$base_preset = $presets.configurePresets | Where-Object name -eq $configure_preset.inherits
$binary_directory = if ($configure_preset.binaryDir) { $configure_preset.binaryDir } else { $base_preset.binaryDir }
$binary_directory = $binary_directory.Replace('${presetName}', $configure_preset.name)
if (-not (Test-Path "$binary_directory/CMakeCache.txt")) { throw "Missing existing cache: $binary_directory" }
$cache_text = Get-Content "$binary_directory/CMakeCache.txt" -Raw
$instance_match = [regex]::Match($cache_text, '(?m)^CMAKE_GENERATOR_INSTANCE:[^=]+=(.+)$')
$generator_instance = $instance_match.Groups[1].Value.Trim()
if (-not (Test-Path "$generator_instance/Common7/IDE")) { throw 'The cached Visual Studio installation was not found.' }
$vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
$installations = & $vswhere -all -products '*' -format json | ConvertFrom-Json
if (-not $Vcperf) {
    $candidates = @(foreach ($installation in $installations) {
        Get-ChildItem "$($installation.installationPath)/VC/Tools/MSVC/*/bin/Hostx64/x64/vcperf.exe" -ErrorAction SilentlyContinue
    })
    # The existing CMake cache is authoritative even for an unregistered installation.
    $candidates += @(Get-ChildItem "$generator_instance/VC/Tools/MSVC/*/bin/Hostx64/x64/vcperf.exe" -ErrorAction SilentlyContinue)
    # Some vcperf binaries have no PE version resource (FileVersionRaw = 0.0.0.0).
    # Select by the owning MSVC toolset directory rather than silently taking the first older binary.
    $Vcperf = ($candidates | Sort-Object FullName -Unique | Sort-Object {
        $toolset_match = [regex]::Match($_.FullName, '[/\\]MSVC[/\\]([^/\\]+)[/\\]')
        if ($toolset_match.Success) { [version]$toolset_match.Groups[1].Value } else { [version]'0.0' }
    } -Descending | Select-Object -First 1).FullName
}
if (-not $Vcperf) { throw 'vcperf not found.' }
$session_name = 'AiluCompile_' + [guid]::NewGuid().ToString('N')
$cmake = (Get-Command cmake).Source
$arguments = @('--build', '--preset', 'build-debug', '--target', 'Editor', '--', '/t:Rebuild',
    "/bl:$OutputDirectory/build.binlog", '/fl', "/flp:logfile=$OutputDirectory/msbuild-diagnostic.log;verbosity=diagnostic", '/clp:PerformanceSummary')
$metadata = [ordered]@{
    schema_version = 1; repository = $Repository; binary_directory = $binary_directory; configuration = $build_preset.configuration
    cmake = $cmake; arguments = $arguments; vcperf = $Vcperf; python = $Python; session = $session_name; trace_mode = '/noadmin /level3'
    installations = $installations; logical_processors = [Environment]::ProcessorCount; os = [Environment]::OSVersion.VersionString
    started = $null; ended = $null; build_wall_seconds = $null; start_exit_code = $null; build_exit_code = $null; stop_exit_code = $null; analyze_exit_code = $null
}
Push-Location $Repository
try {
    git rev-parse HEAD | Set-Content "$OutputDirectory/commit.txt"
    git status --porcelain=v1 --ignore-submodules | Set-Content "$OutputDirectory/status-before.txt"
    git diff --binary --ignore-submodules 2> "$OutputDirectory/git-diff-warnings.log" | Set-Content -Encoding utf8 "$OutputDirectory/worktree-before.patch"
    git diff --cached --binary --ignore-submodules 2> "$OutputDirectory/git-index-warnings.log" | Set-Content -Encoding utf8 "$OutputDirectory/index-before.patch"
    Copy-Item "$binary_directory/CMakeCache.txt" "$OutputDirectory/CMakeCache.txt"
    Copy-Item "$Repository/CMakePresets.json" "$OutputDirectory/CMakePresets.json"
    $cache_text = Get-Content "$binary_directory/CMakeCache.txt" -Raw
    $instance_match = [regex]::Match($cache_text, '(?m)^CMAKE_GENERATOR_INSTANCE:[^=]+=(.+)$')
    $generator_instance = $instance_match.Groups[1].Value.Trim()
    $msbuild_path = Join-Path $generator_instance 'MSBuild/Current/Bin/amd64/MSBuild.exe'
    $compiler_config = Get-ChildItem "$binary_directory/CMakeFiles/*/CMakeCXXCompiler.cmake" | Select-Object -First 1
    $compiler_match = [regex]::Match((Get-Content $compiler_config.FullName -Raw), 'set\(CMAKE_CXX_COMPILER "([^"]+)"\)')
    $compiler_path = $compiler_match.Groups[1].Value
    [ordered]@{
        captured_at = (Get-Date).ToString('o'); time_zone = (Get-TimeZone).Id
        cpu = Get-CimInstance Win32_Processor | Select-Object Name, NumberOfCores, NumberOfLogicalProcessors
        computer = Get-CimInstance Win32_ComputerSystem | Select-Object TotalPhysicalMemory
        os = Get-CimInstance Win32_OperatingSystem | Select-Object Caption, Version, BuildNumber
        cmake = $cmake; cmake_version = (& $cmake --version | Select-Object -First 1)
        generator_instance = $generator_instance; msbuild = $msbuild_path; msbuild_version = (& $msbuild_path -version -nologo)
        compiler = $compiler_path; compiler_version = (Get-Item $compiler_path).VersionInfo.FileVersion
        logical_processors = [Environment]::ProcessorCount
    } | ConvertTo-Json -Depth 6 | Set-Content "$OutputDirectory/environment.json"
    & $Python "$PSScriptRoot/Snapshot-CompileInputs.py" $Repository $OutputDirectory before
    if ($LASTEXITCODE -ne 0) { throw 'Compile input snapshot failed.' }
    & $Python "$PSScriptRoot/Snapshot-CompileProjects.py" $binary_directory $OutputDirectory before
    if ($LASTEXITCODE -ne 0) { throw 'Configured project snapshot failed.' }
    & $Vcperf /start /noadmin /level3 $session_name *> "$OutputDirectory/vcperf-start.log"
    $metadata.start_exit_code = $LASTEXITCODE
    $metadata | ConvertTo-Json -Depth 12 | Set-Content "$OutputDirectory/capture.json"
    if ($LASTEXITCODE -ne 0) { throw "vcperf start failed; see $OutputDirectory/vcperf-start.log" }
    try {
        $metadata.started = (Get-Date).ToString('o')
        $timer = [Diagnostics.Stopwatch]::StartNew()
        & $cmake @arguments *> "$OutputDirectory/build-console.log"
        $metadata.build_exit_code = $LASTEXITCODE
        $timer.Stop()
        $metadata.build_wall_seconds = $timer.Elapsed.TotalSeconds
        $metadata.ended = (Get-Date).ToString('o')
    } finally {
        & $Vcperf /stopnoanalyze $session_name "$OutputDirectory/raw.etl" *> "$OutputDirectory/vcperf-stop.log"
        $metadata.stop_exit_code = $LASTEXITCODE
        $metadata | ConvertTo-Json -Depth 12 | Set-Content "$OutputDirectory/capture.json"
    }
    if ($metadata.stop_exit_code -eq 0) {
        & $Vcperf /analyze /templates "$OutputDirectory/raw.etl" /timetrace "$OutputDirectory/timetrace.json" *> "$OutputDirectory/vcperf-analyze.log"
        $metadata.analyze_exit_code = $LASTEXITCODE
    }
} finally {
    git status --porcelain=v1 --ignore-submodules | Set-Content "$OutputDirectory/status-after.txt"
    Copy-Item "$binary_directory/CMakeCache.txt" "$OutputDirectory/CMakeCache-after.txt"
    & $Python "$PSScriptRoot/Snapshot-CompileProjects.py" $binary_directory $OutputDirectory after
    & $Python "$PSScriptRoot/Snapshot-CompileInputs.py" $Repository $OutputDirectory after
    $metadata | ConvertTo-Json -Depth 12 | Set-Content "$OutputDirectory/capture.json"
    Pop-Location
}
$metadata | ConvertTo-Json -Depth 3
if ($metadata.build_exit_code -ne 0 -or $metadata.stop_exit_code -ne 0 -or $metadata.analyze_exit_code -ne 0) { exit 1 }
