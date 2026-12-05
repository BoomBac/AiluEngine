#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $manifest_path,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string] $approved_shared_sha,
    [ValidateSet('m1', 'm2', 'm3')][string] $milestone = 'm1'
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\Scripts\Parallel\Peripheral.Common.ps1')
$manifest_path = FullPath $manifest_path
$suite = ReadSuite (Split-Path (Split-Path $manifest_path -Parent) -Parent)
$manifest = ReadTask $suite 'native-physics'
if ((FullPath $manifest.worktree) -ne (FullPath (Join-Path $PSScriptRoot '..')) -or
    (FullPath $env:TEMP) -ne (Join-Path $manifest.tests 'temp')) {
    throw 'Use this task wrapper Invoke -resource Desktop with the own native-physics manifest'
}
$null = CheckTask $suite $manifest
$session_path = Join-Path $manifest.project '.ailu\editor_session.json'
if (Test-Path -LiteralPath $session_path) {
    throw 'Existing session must be audited; this launcher never overwrites an unknown session'
}
$run = Join-Path $manifest.tests ($milestone + '-live-' + [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssffff'))
NewDirectory $run
$editor_path = Join-Path $manifest.binaries 'out\editor\bin\x64\debug\Editor.exe'
$receipt = @{ result = 'RUNNING'; run = $run; project = $manifest.project; runtime = $manifest.runtime;
    source_head = (git.exe -C $manifest.worktree rev-parse HEAD).Trim(); validation_context = 'approved_shared_commit';
    shared_sha = $approved_shared_sha; editor = $editor_path; session_archived = $false }
$editor = $null
$stdout = $null
$stderr = $null
try {
    $start = [Diagnostics.ProcessStartInfo]::new($editor_path)
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WorkingDirectory = $manifest.runtime
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    foreach ($argument in @((Join-Path $manifest.project 'Peripheral.ailuproject'), '--editor-user-dir', $manifest.runtime,
        '--dock-layout', (Join-Path $manifest.runtime 'dock_layout.json'), '--automation-grant=all')) {
        $start.ArgumentList.Add($argument)
    }
    $editor = [Diagnostics.Process]::Start($start)
    $receipt.editor_pid = $editor.Id
    $stdout = $editor.StandardOutput.ReadToEndAsync()
    $stderr = $editor.StandardError.ReadToEndAsync()
    $deadline = [DateTime]::UtcNow.AddSeconds(150)
    while (-not (Test-Path -LiteralPath $session_path)) {
        if ($editor.HasExited) { throw "Private Editor exited at startup: $($editor.ExitCode)" }
        if ([DateTime]::UtcNow -gt $deadline) { throw 'Private Editor startup timed out' }
        Start-Sleep -Milliseconds 200
    }
    $session = ReadJson $session_path
    if ($session.pid -ne $editor.Id -or (FullPath $session.project_path) -ne $manifest.project -or
        $session.pipe_name -notmatch '^\\\\[.]\\pipe\\ailu_editor_' -or [string]::IsNullOrWhiteSpace($session.session_id)) {
        throw 'Session PID/project/pipe identity does not match this launcher'
    }
    $receipt.session_id = $session.session_id
    $receipt.pipe_name = $session.pipe_name
    $receipt.editor_sha256 = (Get-FileHash -LiteralPath $editor_path).Hash
    $receipt.engine_sha256 = (Get-FileHash -LiteralPath (Join-Path (Split-Path $editor_path -Parent) 'Engine_d.dll')).Hash
    WriteJson (Join-Path $run 'session.json') $session
    WriteJson (Join-Path $run 'ready.json') $receipt
    Write-Output "READY own Editor pid=$($editor.Id) evidence=$run"
    $editor.WaitForExit()
    $receipt.exit_code = $editor.ExitCode
    $receipt.result = if ($editor.ExitCode -eq 0) { 'EXITED' } else { 'FAIL' }
    if ($editor.ExitCode -ne 0) { throw "Owned Editor failed with exit code $($editor.ExitCode)" }
}
catch {
    $receipt.result = 'FAIL'
    $receipt.error = "$_"
    if ($editor -and -not $editor.HasExited) {
        $editor.Kill()
        $editor.WaitForExit()
        $receipt.own_startup_forced_exit = $true
    }
    throw
}
finally {
    if ($editor -and $editor.HasExited) {
        $receipt.exit_code = $editor.ExitCode
        if ($stdout) { [IO.File]::WriteAllText((Join-Path $run 'editor.stdout.log'), $stdout.GetAwaiter().GetResult()) }
        if ($stderr) { [IO.File]::WriteAllText((Join-Path $run 'editor.stderr.log'), $stderr.GetAwaiter().GetResult()) }
        if ($editor.ExitCode -eq 0 -and (Test-Path -LiteralPath $session_path) -and $receipt.ContainsKey('session_id')) {
            $retained = ReadJson $session_path
            if ($retained.pid -eq $receipt.editor_pid -and $retained.session_id -eq $receipt.session_id -and
                $retained.pipe_name -eq $receipt.pipe_name -and (FullPath $retained.project_path) -eq $manifest.project -and
                -not (Get-Process -Id $retained.pid -ErrorAction SilentlyContinue)) {
                Copy-Item -LiteralPath $session_path -Destination (Join-Path $run 'completed-session.json')
                Remove-Item -LiteralPath $session_path
                $receipt.session_archived = $true
            }
        }
        $editor.Dispose()
    }
    WriteJson (Join-Path $run 'editor-lifecycle.json') $receipt
}
