#requires -Version 7.2
[CmdletBinding()]
param([string] $suite_root = 'F:\AiluEngine\Parallel\ai-native-gameplay-20261204')

. (Join-Path $PSScriptRoot 'Peripheral.Common.ps1')
$suite = ReadSuite $suite_root
$tasks = @('native-physics', 'native-animation', 'native-ui')
$manifests = @($tasks | ForEach-Object { ReadTask $suite $_ })
$rows = @()
$probes = [Collections.Generic.List[string]]::new()
$run_id = 's0-' + [guid]::NewGuid().ToString('N')
$report_dir = Join-Path $suite.artifact_root 'environment-validation'
NewDirectory $report_dir
$report_path = Join-Path $report_dir "$run_id.json"
$result = @{ schema = 1; run_id = $run_id; baseline = $suite.baseline; started_utc = [DateTime]::UtcNow.ToString('o'); result = 'FAIL' }

function AssertDistinct([string] $label, $values) {
    if (@($values | Sort-Object -Unique).Count -ne $tasks.Count) { throw "Task paths/identities overlap: $label" }
}

function ExpectRejected([scriptblock] $operation, [string] $message) {
    try { & $operation | Out-Null }
    catch {
        if ($_.Exception.Message -like "*$message*") { return }
        throw
    }
    throw "Guard accepted invalid input: $message"
}

function CreateProbe([string] $path, [string] $content) {
    NoReparse $path
    $stream = [IO.File]::Open($path, 'CreateNew', 'Write', 'None')
    $probes.Add($path)
    try {
        $bytes = [Text.Encoding]::UTF8.GetBytes($content)
        $stream.Write($bytes, 0, $bytes.Length)
    }
    finally { $stream.Dispose() }
}

try {
    foreach ($manifest in $manifests) {
        $null = CheckTask $suite $manifest
        $index = FullPath ((Git $manifest.worktree @('rev-parse', '--path-format=absolute', '--git-path', 'index')) -join '')
        $git_dir = FullPath ((Git $manifest.worktree @('rev-parse', '--absolute-git-dir')) -join '')
        $submodules = @()
        foreach ($line in @(Git $manifest.worktree @('ls-tree', '-r', 'HEAD') | Where-Object { $_ -match '^160000 commit ' })) {
            $relative = ("$line" -split "`t", 2)[1]
            $submodule = Join-Path $manifest.worktree $relative
            $submodules += @{ path = $relative; index = FullPath ((Git $submodule @('rev-parse', '--path-format=absolute', '--git-path', 'index')) -join '') }
        }
        $aht_root = Join-Path $manifest.worktree 'AiluHeadTool\bin\x64\debug'
        $aht_files = @('AiluHeadTool.exe', 'AHT\aht.ini', 'AHT\cache.txt', 'AHT\class_ns_map.txt')
        foreach ($relative in $aht_files) {
            if (-not (Test-Path -LiteralPath (Join-Path $aht_root $relative) -PathType Leaf)) { throw "Missing generated-tool output: $($manifest.task)/$relative" }
        }
        $smoke_exe = Join-Path $manifest.binaries 'out\test\bin\x64\debug\RhiDeviceCapsSmoke.exe'
        if (-not (Test-Path -LiteralPath $smoke_exe -PathType Leaf)) { throw "Missing task smoke output: $smoke_exe" }
        if ((Get-FileHash -LiteralPath (Join-Path $aht_root 'AHT\aht.ini')).Hash -ne
            (Get-FileHash -LiteralPath (Join-Path $manifest.worktree 'AiluHeadTool\aht.ini')).Hash) { throw "AHT runtime config differs: $($manifest.task)" }
        $cache = Join-Path $manifest.build 'CMakeCache.txt'
        $stamp = Join-Path $manifest.build 'ailu_reflection_codegen.stamp'
        if (-not (Test-Path -LiteralPath $cache) -or -not (Test-Path -LiteralPath $stamp)) { throw "Task has not configured/generated: $($manifest.task)" }
        $descriptor = ReadJson (Join-Path $manifest.project 'Peripheral.ailuproject')
        $paths = @{}
        foreach ($key in @('worktree', 'build', 'binaries', 'runtime', 'project', 'tests', 'player')) { $paths[$key] = FullPath $manifest[$key] }
        $rows += @{ task = $manifest.task; paths = $paths; git_dir = $git_dir; index = $index; submodules = $submodules;
            project_guid = $descriptor._project_guid; session_path = Join-Path $manifest.project '.ailu\editor_session.json';
            generated = Join-Path $manifest.worktree 'Engine\Inc\generated'; aht_root = $aht_root;
            aht_config_sha256 = (Get-FileHash -LiteralPath (Join-Path $aht_root 'AHT\aht.ini')).Hash;
            cmake_cache = $cache; reflection_stamp = $stamp; smoke_exe = $smoke_exe;
            executable_outputs = @(Get-ChildItem -File -Recurse -LiteralPath $manifest.binaries -Filter '*.exe' | Select-Object -ExpandProperty FullName) }
    }
    foreach ($key in @('worktree', 'build', 'binaries', 'runtime', 'project', 'tests', 'player')) { AssertDistinct $key @($rows | ForEach-Object { $_.paths[$key] }) }
    foreach ($key in @('git_dir', 'index', 'project_guid', 'session_path', 'generated', 'aht_root', 'cmake_cache', 'reflection_stamp')) {
        AssertDistinct $key @($rows | ForEach-Object { $_[$key] })
    }
    foreach ($submodule in $rows[0].submodules) {
        $relative = $submodule.path
        AssertDistinct "submodule index $relative" @($rows | ForEach-Object { @($_.submodules | Where-Object { $_.path -eq $relative })[0].index })
    }
    foreach ($manifest in $manifests) {
        foreach ($relative in @("Engine\Inc\$run_id.txt", "Engine\Inc\generated\$run_id.txt")) {
            $probe = Join-Path $manifest.worktree $relative
            CreateProbe $probe $manifest.task
            foreach ($other in $manifests | Where-Object { $_.task -ne $manifest.task }) {
                if (Test-Path -LiteralPath (Join-Path $other.worktree $relative)) { throw "Source/generated write leaked from $($manifest.task) to $($other.task)" }
            }
            Remove-Item -LiteralPath $probe
            $null = $probes.Remove($probe)
        }
        $bad_manifest = $manifest.Clone()
        $bad_manifest.managed_files = $manifest.managed_files.Clone()
        $bad_manifest.managed_files['CMakePresets.json'] = 'invalid-s0-hash'
        ExpectRejected { CheckTask $suite $bad_manifest } 'Managed preset changed'
        $session_path = Join-Path $manifest.project '.ailu\editor_session.json'
        if (Test-Path -LiteralPath $session_path) { throw "Close this task Editor/remove stale session through its owner before guard test: $session_path" }
        try {
            $foreign_project = @($manifests | Where-Object { $_.task -ne $manifest.task })[0].project
            CreateProbe $session_path (@{ project_path = $foreign_project; pipe_name = '\\.\pipe\ailu_editor_s0_probe'; pid = 0 } | ConvertTo-Json)
            ExpectRejected { CheckTask $suite $manifest } 'Session project/pipe mismatch'
        }
        finally {
            if ($probes.Contains($session_path)) { Remove-Item -LiteralPath $session_path; $null = $probes.Remove($session_path) }
        }
    }
    foreach ($row in $rows) {
        $manifest = @($manifests | Where-Object { $_.task -eq $row.task })[0]
        InvokeTaskProcess $suite $manifest Cpu $row.smoke_exe @()
        $row.smoke_exit_code = 0
    }
    $sdk_probe = Join-Path $suite.deps 'freetype\include\freetype\freetype.h'
    $sdk_hash = (Get-FileHash -LiteralPath $sdk_probe).Hash
    $sdk_rejected = $false
    try {
        $stream = [IO.File]::Open($sdk_probe, 'Open', 'ReadWrite', 'Read')
        $stream.Dispose()
    }
    catch [UnauthorizedAccessException] { $sdk_rejected = $true }
    if (-not $sdk_rejected) { throw 'Nested SDK source permits write access' }
    if ((Get-FileHash -LiteralPath $sdk_probe).Hash -ne $sdk_hash) { throw 'SDK probe file changed' }
    $result.sdk_write_guard = @{ file = $sdk_probe; sha256 = $sdk_hash; rejected = $true }
    $result.source_generated_probe = 'PASS'
    $result.session_guard = 'PASS'
    $result.managed_preset_hash_guard = 'PASS'
    $result.result = 'PASS'
}
catch { $result.error = $_.Exception.Message; throw }
finally {
    foreach ($probe in $probes) { Remove-Item -LiteralPath $probe -ErrorAction Continue }
    $result.tasks = $rows
    $result.finished_utc = [DateTime]::UtcNow.ToString('o')
    WriteJson $report_path $result
    Write-Output "Isolation result=$($result.result) report=$report_path"
}
