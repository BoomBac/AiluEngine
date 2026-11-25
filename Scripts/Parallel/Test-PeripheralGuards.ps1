#requires -Version 7.2
[CmdletBinding()]
param([string] $suite_root = 'F:\AiluEngine\Parallel\ai-peripheral-env-20261124', [string] $cleanup_task = 'cleanup-probe')
. (Join-Path $PSScriptRoot 'Peripheral.Common.ps1')
$tool = Join-Path $PSScriptRoot 'PeripheralWorkspace.ps1'
$suite = ReadSuite $suite_root
$a = ReadTask $suite 'verify-a'
$b = ReadTask $suite 'verify-b'
$root = Join-Path $suite.artifact_root ("guard-validation\run-{0}" -f [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssffff'))
NewDirectory $root
$results = [Collections.Generic.List[object]]::new()

function ExpectReject([scriptblock] $operation, [string] $pattern, [string] $name) {
    $refused = $false
    try { & $operation | Out-Null }
    catch { if ("$_" -notmatch $pattern) { throw }; $refused = $true }
    if (-not $refused) { throw "Expected rejection: $name" }
    $results.Add(@{ name = $name; result = 'PASS' })
    Write-Host "PASS: $name"
}

try {
    foreach ($file in @('freetype\CMakeLists.txt', 'Packages\dxc\lib\x64\dxcompiler.lib')) {
        ExpectReject {
            $stream = [IO.File]::Open((Join-Path $suite.deps $file), 'Open', 'ReadWrite', 'None'); $stream.Dispose()
        } 'denied|拒绝' "Nested SDK file is read-only: $file"
    }
    $junction = Join-Path $a.runtime 'peer-junction'
    if (Test-Path -LiteralPath $junction) { throw 'Unexpected existing junction probe' }
    try {
        New-Item -ItemType Junction -Path $junction -Target $b.runtime | Out-Null
        ExpectReject { CheckTask $suite $a } 'reparse' 'Cross-task writable junction is refused'
    }
    finally {
        if (Test-Path -LiteralPath $junction) {
            if (-not (IsWithin $junction $a.runtime) -or (Get-Item -LiteralPath $junction).LinkType -ne 'Junction') { throw 'Unsafe junction cleanup' }
            [IO.Directory]::Delete($junction)
        }
    }
    $manifest_path = Join-Path $suite.root 'tasks\verify-a.json'
    $manifest_bytes = [IO.File]::ReadAllBytes($manifest_path)
    try {
        $tampered = ReadJson $manifest_path
        $tampered.build = 'F:\AiluEngine\build\debug'
        WriteJson $manifest_path $tampered
        ExpectReject {
            & $tool -action Remove -suite_root $suite_root -task verify-a -apply
        } 'Managed path changed' 'Cleanup rejects a forged shared build path'
    }
    finally { [IO.File]::WriteAllBytes($manifest_path, $manifest_bytes) }
    $session_path = Join-Path $a.project '.ailu\editor_session.json'
    if (Test-Path -LiteralPath $session_path) { throw 'Live or stale session exists; do not overwrite it for a probe' }
    try {
        WriteJson $session_path @{ project_path = $b.project; pid = $PID; pipe_name = '\\.\pipe\ailu_editor_guard-probe'; session_id = 'guard-probe' }
        ExpectReject { CheckTask $suite $a } 'Session project/pipe mismatch' 'MCP session from peer project is refused'
        WriteJson $session_path @{ project_path = $a.project; pid = $PID; pipe_name = '\\.\pipe\ailu_editor_guard-probe'; session_id = 'guard-probe' }
        ExpectReject { CheckTask $suite $a } 'different executable' 'MCP session PID reuse with wrong executable is refused'
    }
    finally {
        if (-not (IsWithin $session_path $a.project)) { throw 'Unsafe session probe cleanup' }
        Remove-Item -LiteralPath $session_path
    }
    ExpectReject { & $tool -action Mcp -suite_root $suite_root -task verify-a } 'no MCP session' 'MCP refuses startup without an Editor session'
    $crash_script = Join-Path $root 'crash-lock-owner.ps1'
    [IO.File]::WriteAllText($crash_script, @'
param($common)
. $common
$lock = AcquireResourceLock 'crash-probe' 'Gpu'
[Environment]::Exit(17)
'@)
    $start_info = [Diagnostics.ProcessStartInfo]::new((ResolveApplication 'pwsh'))
    $start_info.UseShellExecute = $false
    $start_info.CreateNoWindow = $true
    foreach ($argument in @('-NoProfile', '-File', $crash_script, '-common', (Join-Path $PSScriptRoot 'Peripheral.Common.ps1'))) {
        $start_info.ArgumentList.Add($argument)
    }
    $process = [Diagnostics.Process]::Start($start_info)
    try { $process.WaitForExit(); if ($process.ExitCode -ne 17) { throw 'Crash-lock probe failed to acquire ownership' } }
    finally { $process.Dispose() }
    $lock = AcquireResourceLock 'post-crash-probe' 'Desktop'
    $lock.stream.Dispose()
    $results.Add(@{ name = 'OS lock releases after hard process exit'; result = 'PASS' })
    Write-Host 'PASS: OS lock releases after hard process exit'
    # A separate disposable third Worktree exercises actual removal; the two validation Worktrees stay available for review.
    & $tool -action New -suite_root $suite_root -task $cleanup_task | Out-Null
    $cleanup = ReadTask $suite $cleanup_task
    $preview = & $tool -action Remove -suite_root $suite_root -task $cleanup_task
    if ($preview.action -ne 'PREVIEW') { throw 'Missing cleanup preview' }
    $removed = & $tool -action Remove -suite_root $suite_root -task $cleanup_task -apply
    if ($removed.action -ne 'ARCHIVED' -or (Test-Path -LiteralPath $cleanup.worktree)) { throw 'Worktree removal did not complete' }
    foreach ($path in @($removed.archive, $cleanup.build, $cleanup.binaries, $cleanup.tests)) {
        if (-not (Test-Path -LiteralPath $path)) { throw "Cleanup lost retained directory: $path" }
    }
    $null = Git $suite.repo @('show-ref', '--verify', "refs/heads/$($cleanup.branch)")
    $results.Add(@{ name = 'Actual safe cleanup archives all source files and retains branch/build/binaries/evidence';
        result = 'PASS'; archive = $removed.archive })
    Write-Host 'PASS: actual safe cleanup with source archive and retained outputs'
    WriteJson (Join-Path $root 'report.json') @{ result = 'PASS'; checks = $results }
}
catch { WriteJson (Join-Path $root 'report.json') @{ result = 'FAIL'; error = "$_"; checks = $results }; throw }
