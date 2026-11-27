#requires -Version 7.2
param([Parameter(Mandatory)][string] $suite_root, [Parameter(Mandatory)][string] $evidence_root)
$ErrorActionPreference = 'Stop'
$task = Get-Content -Raw -LiteralPath (Join-Path $suite_root 'tasks/s6.json') | ConvertFrom-Json
if (Test-Path -LiteralPath $evidence_root) { throw 'Choose a fresh native evidence root' }
$null = New-Item -ItemType Directory -Path $evidence_root
$editor = Join-Path $task.binaries 'out/editor/bin/x64/debug/Editor.exe'
$start = [Diagnostics.ProcessStartInfo]::new($editor)
$start.UseShellExecute = $false
$start.WorkingDirectory = $task.runtime
foreach ($argument in @((Join-Path $task.project 'Peripheral.ailuproject'),'--dock-layout',(Join-Path $task.runtime 'dock_layout.json'),'--automation-grant','read_only,safe_write,external_effect')) {
    $start.ArgumentList.Add($argument)
}
$editor_process = [Diagnostics.Process]::Start($start)
@{ executable=$editor; pid=$editor_process.Id; cwd=$start.WorkingDirectory; arguments=@($start.ArgumentList); utc=[DateTime]::UtcNow.ToString('o') } |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $evidence_root 'editor-start.json')
try {
    while (-not $editor_process.HasExited) {
        $request = Join-Path $evidence_root 'request-cli-parity'
        $finished = Join-Path $evidence_root 'cli-parity-finished.json'
        if ((Test-Path -LiteralPath $request) -and -not (Test-Path -LiteralPath $finished)) {
            try {
                & (Join-Path $task.worktree 'Test/ReleaseTools/BuildSavedFixture.ps1') `
                    -build_tool (Join-Path $task.binaries 'out/test/bin/x64/debug/AiluBuild.exe') `
                    -project_file (Join-Path $task.project 'Peripheral.ailuproject') `
                    -player (Join-Path $task.player 'out/player/bin/x64/debug/Player.exe') `
                    -evidence_root (Join-Path $evidence_root 'cli-parity') `
                    -package_output (Join-Path $task.project 'Build/Windows-x64/m2-cli-parity') -build_id 's6-m2-cli-parity'
                @{ result='PASS' } | ConvertTo-Json | Set-Content -LiteralPath $finished
            }
            catch { @{ result='FAIL'; error=$_.Exception.Message } | ConvertTo-Json | Set-Content -LiteralPath $finished }
        }
        Start-Sleep -Milliseconds 200
    }
    @{ exit_code=$editor_process.ExitCode; utc=[DateTime]::UtcNow.ToString('o') } | ConvertTo-Json |
        Set-Content -LiteralPath (Join-Path $evidence_root 'editor-exit.json')
    if ($editor_process.ExitCode -ne 0) { throw "Editor exit $($editor_process.ExitCode)" }
}
finally {
    if (-not $editor_process.HasExited) { $editor_process.WaitForExit() }
    $editor_process.Dispose()
}