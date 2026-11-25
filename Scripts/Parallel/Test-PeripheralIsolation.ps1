#requires -Version 7.2
[CmdletBinding()]
param([string] $suite_root = 'F:\AiluEngine\Parallel\ai-peripheral-env-20261124', [switch] $reuse_tasks)
. (Join-Path $PSScriptRoot 'Peripheral.Common.ps1')
$tool = Join-Path $PSScriptRoot 'PeripheralWorkspace.ps1'
$suite = ReadSuite $suite_root
$report_root = Join-Path $suite.artifact_root ("environment-validation\run-{0}" -f [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssffff'))
NewDirectory $report_root
$results = [Collections.Generic.List[object]]::new()

function Assert([bool] $condition, [string] $name) {
    if (-not $condition) { throw "FAIL: $name" }
    $results.Add(@{ name = $name; result = 'PASS' })
    Write-Host "PASS: $name"
}

function MustReject([scriptblock] $operation, [string] $pattern, [string] $name) {
    $rejected = $false
    try { & $operation | Out-Null }
    catch { if ("$_" -notmatch $pattern) { throw }; $rejected = $true }
    Assert $rejected $name
}

function ProtectedInventory {
    $entries = [ordered]@{}
    $paths = @(Git $suite.repo @('ls-files', 'Engine/Inc', 'Engine/Src', 'Editor/Inc', 'Editor/Src', 'AiluHeadTool', 'Test',
        'CMakeLists.txt', 'CMakePresets.json', 'Editor/EditorConfig.json', 'Editor/EngineConfig.json', 'Editor/dock_layout.json'))
    foreach ($relative in $paths) {
        $path = Join-Path $suite.repo $relative
        if (Test-Path -LiteralPath $path -PathType Leaf) { $entries[$relative] = (Get-FileHash -LiteralPath $path).Hash }
    }
    foreach ($path in @('F:\AiluEngine\build\debug\CMakeCache.txt', 'F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe',
        'F:\AiluEngine\artifacts\out\engine\lib\x64\Debug\Engine_d.dll', (Join-Path $suite.repo 'AiluHeadTool\bin\x64\debug\AiluHeadTool.exe'))) {
        if (Test-Path -LiteralPath $path -PathType Leaf) { $entries[$path] = (Get-FileHash -LiteralPath $path).Hash }
    }
    return $entries
}

function StartScript([string] $script, [string[]] $arguments, [string] $name) {
    $start_info = [Diagnostics.ProcessStartInfo]::new((ResolveApplication 'pwsh'))
    $start_info.UseShellExecute = $false
    $start_info.CreateNoWindow = $true
    $start_info.RedirectStandardOutput = $true
    $start_info.RedirectStandardError = $true
    foreach ($argument in @('-NoProfile', '-File', $script) + $arguments) { $start_info.ArgumentList.Add($argument) }
    $process = [Diagnostics.Process]::Start($start_info)
    return @{ process = $process; stdout = $process.StandardOutput.ReadToEndAsync(); stderr = $process.StandardError.ReadToEndAsync(); name = $name }
}

function FinishScript($run) {
    $run.process.WaitForExit()
    [IO.File]::WriteAllText((Join-Path $report_root "$($run.name).stdout.txt"), $run.stdout.GetAwaiter().GetResult())
    [IO.File]::WriteAllText((Join-Path $report_root "$($run.name).stderr.txt"), $run.stderr.GetAwaiter().GetResult())
    $exit_code = $run.process.ExitCode
    $run.process.Dispose()
    return $exit_code
}

try {
    $protected_before = ProtectedInventory
    WriteJson (Join-Path $report_root 'protected-before.json') $protected_before
    foreach ($name in @('verify-a', 'verify-b')) {
        if (-not $reuse_tasks) { & $tool -action New -suite_root $suite_root -task $name | Out-Null }
        & $tool -action Check -suite_root $suite_root -task $name | Out-Null
    }
    $a = ReadTask $suite 'verify-a'
    $b = ReadTask $suite 'verify-b'
    Assert ((Git $a.worktree @('rev-parse', 'HEAD')) -eq (Git $b.worktree @('rev-parse', 'HEAD'))) 'Both Worktrees use the fixed common commit'
    foreach ($key in @('worktree', 'build', 'binaries', 'runtime', 'project', 'tests')) {
        Assert ($a[$key] -ne $b[$key] -and -not (IsWithin $a[$key] $b[$key]) -and -not (IsWithin $b[$key] $a[$key])) "Disjoint $key paths"
    }
    MustReject { & $tool -action New -suite_root $suite_root -task 'verify-a' } 'already exists' 'Duplicate task refuses overwrite'
    MustReject { ReadTask $suite '../master' } 'lowercase' 'Task path traversal refused'
    foreach ($manifest in @($a, $b)) {
        foreach ($file in @('Test/peripheral-source-probe.txt')) {
            [IO.File]::WriteAllText((Join-Path $manifest.worktree $file), $manifest.task)
        }
    }
    Assert ((Get-Content -Raw -LiteralPath (Join-Path $a.worktree 'Test/peripheral-source-probe.txt')) -eq 'verify-a' -and
        (Get-Content -Raw -LiteralPath (Join-Path $b.worktree 'Test/peripheral-source-probe.txt')) -eq 'verify-b') 'Physical source write isolation'
    MustReject { & $tool -action Remove -suite_root $suite_root -task 'verify-a' -apply } 'unreviewed change' 'Cleanup rejects untracked source changes'
    foreach ($manifest in @($a, $b)) {
        foreach ($relative in @('Test/peripheral-source-probe.txt')) {
            $path = Join-Path $manifest.worktree $relative
            if (-not (IsWithin $path $manifest.worktree)) { throw 'Probe cleanup boundary violation' }
            Remove-Item -LiteralPath $path
        }
    }
    $preview = & $tool -action Remove -suite_root $suite_root -task 'verify-b'
    Assert ($preview.action -eq 'PREVIEW' -and (Test-Path -LiteralPath $b.worktree)) 'Cleanup defaults to non-destructive preview'
    foreach ($manifest in @($a, $b)) {
        $query = Join-Path $manifest.build '.cmake\api\v1\query'
        NewDirectory $query
        if (-not (Test-Path -LiteralPath (Join-Path $query 'codemodel-v2'))) { [IO.File]::WriteAllText((Join-Path $query 'codemodel-v2'), '') }
    }
    # Configure/build processes are independent. Git creation was intentionally serialized above.
    $configure_runs = @()
    foreach ($manifest in @($a, $b)) {
        $configure_runs += StartScript $tool @('-action', 'Configure', '-suite_root', $suite_root, '-task', $manifest.task) "$($manifest.task)-configure"
    }
    foreach ($run in $configure_runs) { Assert ((FinishScript $run) -eq 0) "$($run.name) real CMake configure" }
    foreach ($manifest in @($a, $b)) {
        $null = CheckTask $suite $manifest
        $reply = Join-Path $manifest.build '.cmake\api\v1\reply'
        $codemodel_file = Get-ChildItem -LiteralPath $reply -Filter 'codemodel-v2-*.json' | Select-Object -First 1
        $codemodel = ReadJson $codemodel_file.FullName
        $artifacts = @()
        foreach ($configuration in $codemodel.configurations) {
            foreach ($target in $configuration.targets) {
                $detail = ReadJson (Join-Path $reply $target.jsonFile)
                if (-not $detail.ContainsKey('artifacts')) { continue }
                foreach ($artifact in $detail.artifacts) {
                    $path = if ([IO.Path]::IsPathRooted($artifact.path)) { FullPath $artifact.path }
                        else { FullPath (Join-Path $manifest.build $artifact.path) }
                    if (-not ((IsWithin $path $manifest.worktree) -or (IsWithin $path $manifest.build) -or (IsWithin $path $manifest.binaries))) {
                        throw "Target $($target.name) emits a shared artifact: $path"
                    }
                    $artifacts += @{ target = $target.name; configuration = $configuration.name; path = $path }
                }
            }
        }
        WriteJson (Join-Path $report_root "$($manifest.task)-target-artifacts.json") $artifacts
        Assert ($artifacts.Count -gt 10) "$($manifest.task): ALL generated target artifact paths are private"
    }
    $build_driver = Join-Path $report_root 'build-driver.ps1'
    [IO.File]::WriteAllText($build_driver, @'
param($tool, $suite_root, $task)
& $tool -action Build -suite_root $suite_root -task $task -targets @('AiluHeadTool', 'ailu_reflection_codegen', 'RhiDeviceCapsSmoke')
'@)
    $build_runs = @()
    foreach ($manifest in @($a, $b)) {
        $build_runs += StartScript $build_driver @('-tool', $tool, '-suite_root', $suite_root, '-task', $manifest.task) "$($manifest.task)-build"
    }
    foreach ($run in $build_runs) { Assert ((FinishScript $run) -eq 0) "$($run.name): build-debug AHT + reflection + CPU smoke" }
    $probe_script = Join-Path $report_root 'runtime-probe.ps1'
    [IO.File]::WriteAllText($probe_script, @'
param($tag, $project, $smoke, $deps)
$ErrorActionPreference = 'Stop'
& $smoke
if ($LASTEXITCODE) { throw 'CPU smoke failed' }
foreach ($relative in @('Library/Artifacts/isolation-probe.txt', 'Intermediate/BuildCache/isolation-probe.txt', '.ailu/isolation-probe.txt')) {
    [IO.File]::WriteAllText((Join-Path $project $relative), $tag)
}
[IO.File]::WriteAllText((Join-Path (Get-Location).Path 'isolation-probe.txt'), $tag)
[IO.File]::WriteAllText((Join-Path $env:TEMP 'isolation-probe.txt'), $tag)
$refused = $false
try { [IO.File]::WriteAllText((Join-Path $deps 'must-not-write.txt'), $tag) }
catch [UnauthorizedAccessException] { $refused = $true }
if (-not $refused) { throw 'Shared dependency write was allowed' }
Write-Output "CPU smoke and runtime probe passed: $tag"
'@)
    $invoke_driver = Join-Path $report_root 'invoke-driver.ps1'
    [IO.File]::WriteAllText($invoke_driver, @'
param($tool, $suite_root, $task, $probe_script)
$suite = Get-Content -Raw (Join-Path $suite_root 'suite.json') | ConvertFrom-Json
$manifest = Get-Content -Raw (Join-Path $suite_root "tasks/$task.json") | ConvertFrom-Json
& $tool -action Invoke -suite_root $suite_root -task $task -command_path $probe_script -command_args @(
    '-tag', $task, '-project', $manifest.project, '-smoke', (Join-Path $manifest.binaries 'out/test/bin/x64/debug/RhiDeviceCapsSmoke.exe'),
    '-deps', $suite.deps)
'@)
    $runtime_runs = @()
    foreach ($manifest in @($a, $b)) {
        $probe_args = @('-tool', $tool, '-suite_root', $suite_root, '-task', $manifest.task, '-probe_script', $probe_script)
        $runtime_runs += StartScript $invoke_driver $probe_args "$($manifest.task)-runtime"
    }
    foreach ($run in $runtime_runs) { Assert ((FinishScript $run) -eq 0) "$($run.name): concurrent real CPU smoke + private cwd/TEMP + read-only SDK" }
    foreach ($manifest in @($a, $b)) {
        foreach ($path in @((Join-Path $manifest.runtime 'isolation-probe.txt'), (Join-Path $manifest.tests 'temp/isolation-probe.txt'),
            (Join-Path $manifest.project 'Library/Artifacts/isolation-probe.txt'),
            (Join-Path $manifest.project 'Intermediate/BuildCache/isolation-probe.txt'), (Join-Path $manifest.project '.ailu/isolation-probe.txt'))) {
            Assert ((Get-Content -Raw -LiteralPath $path) -eq $manifest.task) "$($manifest.task): private runtime/cache/session-path sentinel $path"
        }
        Assert (Test-Path -LiteralPath (Join-Path $manifest.worktree 'AiluHeadTool/bin/x64/debug/AHT/cache.txt')) "$($manifest.task): actual private AHT cache"
    }
    $config_hash_b = (Get-FileHash -LiteralPath (Join-Path $b.runtime 'EditorConfig.json')).Hash
    $config_a = Join-Path $a.runtime 'EditorConfig.json'
    $saved_config = [IO.File]::ReadAllBytes($config_a)
    try {
        [IO.File]::AppendAllText($config_a, "`n ")
        Assert ((Get-FileHash -LiteralPath (Join-Path $b.runtime 'EditorConfig.json')).Hash -eq $config_hash_b) 'Editor config write in A leaves B unchanged'
    }
    finally { [IO.File]::WriteAllBytes($config_a, $saved_config) }
    $unsafe_cache = Join-Path $a.build 'CMakeCache.txt'
    $saved_cache = [IO.File]::ReadAllBytes($unsafe_cache)
    try {
        $text = [IO.File]::ReadAllText($unsafe_cache) -replace '(?m)^AiluBuildPath:PATH=.*$', 'AiluBuildPath:PATH=F:/AiluEngine/artifacts'
        if ($text -eq [IO.File]::ReadAllText($unsafe_cache)) {
            $text = $text -replace '(?m)^AiluBuildPath:STRING=.*$', 'AiluBuildPath:STRING=F:/AiluEngine/artifacts'
        }
        [IO.File]::WriteAllText($unsafe_cache, $text)
        MustReject { CheckTask $suite $a } 'Unsafe CMake cache' 'Tampered shared output cache is refused'
    }
    finally { [IO.File]::WriteAllBytes($unsafe_cache, $saved_cache) }
    $saved_override = $env:AILU_BENCHMARK_ROOT
    try {
        $env:AILU_BENCHMARK_ROOT = 'F:\AiluEngine\artifacts'
        MustReject { CheckTask $suite $a } 'Inherited engine override' 'Inherited AILU environment override is refused'
    }
    finally { $env:AILU_BENCHMARK_ROOT = $saved_override }
    $lock_script = Join-Path $report_root 'lock-probe.ps1'
    [IO.File]::WriteAllText($lock_script, @'
param($common, $ready)
. $common
$held = AcquireResourceLock 'verify-a' 'Gpu'
[IO.File]::WriteAllText($ready, 'ready')
try { Start-Sleep -Seconds 2 }
finally { $held.stream.Dispose() }
'@)
    $ready = Join-Path $report_root 'lock-ready.txt'
    $run = StartScript $lock_script @('-common', (Join-Path $PSScriptRoot 'Peripheral.Common.ps1'), '-ready', $ready) 'lock-holder'
    $deadline = [DateTime]::UtcNow.AddSeconds(20)
    while (-not (Test-Path -LiteralPath $ready) -and -not $run.process.HasExited -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds 50 }
    Assert (Test-Path -LiteralPath $ready) 'Separate process acquired OS lock'
    MustReject { $lock = AcquireResourceLock 'verify-b' 'Desktop'; $lock.stream.Dispose() } 'WAITING_FOR_RESOURCE' 'GPU holder blocks native desktop contender'
    Assert ((FinishScript $run) -eq 0) 'Lock holder completed'
    $lock = AcquireResourceLock 'verify-b' 'Desktop'
    $lock.stream.Dispose()
    Assert $true 'OS lock can be reacquired after release'
    $protected_after = ProtectedInventory
    WriteJson (Join-Path $report_root 'protected-after.json') $protected_after
    $protected_unchanged = ($protected_before | ConvertTo-Json -Compress) -ceq ($protected_after | ConvertTo-Json -Compress)
    Assert $protected_unchanged 'Main tracked sources/configs and sampled existing build products unchanged'
    $deps_after = FileInventory $suite.deps
    $deps_before = ReadJson (Join-Path $suite.artifact_root 'dependencies-sha256.json')
    $deps_unchanged = ($deps_before | ConvertTo-Json -Compress -Depth 10) -ceq ($deps_after | ConvertTo-Json -Compress -Depth 10)
    Assert $deps_unchanged 'All shared snapshot files unchanged after both builds'
    WriteJson (Join-Path $report_root 'report.json') @{ result = 'PASS'; baseline = $suite.baseline; tasks = @($a, $b); checks = $results;
        protected_file_count = $protected_before.Count; dependency_file_count = $deps_after.Count;
        limits = @('No full Engine/Editor/Player build or GPU/visual/native-input acceptance',
            'DDC/Cook/MCP directory sentinels validate path isolation; they are not actual cook results or MCP handshakes') }
}
catch {
    WriteJson (Join-Path $report_root 'report.json') @{ result = 'FAIL'; error = "$_"; checks = $results }
    throw
}
