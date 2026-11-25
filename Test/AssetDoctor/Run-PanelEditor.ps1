param([Parameter(Mandatory)][string] $evidence_root, [string] $layout_fixture)
$ErrorActionPreference = 'Stop'
$worktree = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$suite = (Resolve-Path (Join-Path $worktree '../..')).Path
$manifest = Get-Content -Raw -LiteralPath (Join-Path $suite 'tasks/s4.json') | ConvertFrom-Json
if ($manifest.worktree -ne $worktree) { throw 'Wrong S4 worktree' }
if (Test-Path -LiteralPath $evidence_root) { throw 'Fresh evidence directory required' }
New-Item -ItemType Directory -Path $evidence_root | Out-Null
$backup = @()
foreach ($name in @('EngineConfig.json','EditorConfig.json','dock_layout.json','imgui.ini')) {
    $source = Join-Path $manifest.runtime $name
    $exists = Test-Path -LiteralPath $source
    if ($exists) { Copy-Item -LiteralPath $source -Destination (Join-Path $evidence_root "$name.before") }
    $backup += @{ source = $source; existed = $exists; name = $name; hash = if ($exists) { (Get-FileHash -LiteralPath $source).Hash } else { $null } }
}
$source_widget = Join-Path $worktree 'Editor/Res/UI/main_widget.json'
Copy-Item -LiteralPath $source_widget -Destination (Join-Path $evidence_root 'source-main_widget.json.before')
$backup += @{ source = $source_widget; existed = $true; name = 'source-main_widget.json'; hash = (Get-FileHash -LiteralPath $source_widget).Hash }
if ($layout_fixture) { Copy-Item -LiteralPath $layout_fixture -Destination (Join-Path $manifest.runtime 'dock_layout.json') -Force }
$backup | ConvertTo-Json | Set-Content (Join-Path $evidence_root 'backups.json') -Encoding utf8
$env:PATH = @("$suite\artifacts\s4\out\editor\bin\x64\debug", "$suite\deps\Packages\dxc\bin\x64",
              "$suite\deps\Packages\fbxsdk\lib\vs2019\x64\debug", "$worktree\Engine\Ext\pix",
              "$env:SystemRoot\System32", "$env:SystemRoot\System32\WindowsPowerShell\v1.0") -join ';'
$info = [Diagnostics.ProcessStartInfo]::new((Join-Path $manifest.binaries 'out/editor/bin/x64/debug/Editor.exe'))
$info.UseShellExecute = $false
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
$info.WorkingDirectory = $manifest.runtime
foreach ($argument in @((Join-Path $manifest.project 'Peripheral.ailuproject'), '--dock-layout', (Join-Path $manifest.runtime 'dock_layout.json'),
                        '--automation-grant=external_effect')) { $info.ArgumentList.Add($argument) }
$process = $null
try {
    $process = [Diagnostics.Process]::Start($info)
    $stdout, $stderr = $process.StandardOutput.ReadToEndAsync(), $process.StandardError.ReadToEndAsync()
    @{ pid = $process.Id; executable = $info.FileName; project = $manifest.project; cwd = $manifest.runtime; arguments = @($info.ArgumentList);
       sha256 = (Get-FileHash -LiteralPath $info.FileName).Hash; utc = [DateTime]::UtcNow.ToString('o') } |
        ConvertTo-Json -Depth 5 | Set-Content (Join-Path $evidence_root 'launch.json') -Encoding utf8
    $session_path = Join-Path $manifest.project '.ailu/editor_session.json'
    for ($attempt=0; $attempt -lt 180 -and -not $process.HasExited; ++$attempt) {
        if (Test-Path -LiteralPath $session_path) {
            try {
                $session = Get-Content -Raw -LiteralPath $session_path | ConvertFrom-Json
                if ($session.pid -eq $process.Id) {
                    @{ pid = $process.Id; executable = $info.FileName; project = $manifest.project; evidence = $evidence_root; session = $session_path } |
                        ConvertTo-Json | Set-Content (Join-Path $evidence_root 'ready.json') -Encoding utf8
                    Write-Output "EDITOR_READY pid=$($process.Id) evidence=$evidence_root"
                    break
                }
            } catch { }
        }
        Start-Sleep -Milliseconds 1000
    }
    while (-not $process.HasExited) {
        if (Test-Path -LiteralPath (Join-Path $evidence_root 'request-close')) { $null = $process.CloseMainWindow() }
        Start-Sleep -Milliseconds 500
    }
    $process.WaitForExit()
    $stdout.GetAwaiter().GetResult() | Set-Content (Join-Path $evidence_root 'editor.stdout.log') -Encoding utf8
    $stderr.GetAwaiter().GetResult() | Set-Content (Join-Path $evidence_root 'editor.stderr.log') -Encoding utf8
    @{ exit_code = $process.ExitCode; utc = [DateTime]::UtcNow.ToString('o') } |
        ConvertTo-Json | Set-Content (Join-Path $evidence_root 'exit.json') -Encoding utf8
    if ($process.ExitCode -ne 0) { throw "Editor exited with code $($process.ExitCode)" }
} finally {
    if ($process -and -not $process.HasExited) { $process.CloseMainWindow() | Out-Null; $process.WaitForExit() }
    if ($process) { $process.Dispose() }
    foreach ($record in $backup) {
        if ($record.existed) { Copy-Item -LiteralPath (Join-Path $evidence_root "$($record.name).before") -Destination $record.source -Force }
        elseif (Test-Path -LiteralPath $record.source) { Remove-Item -LiteralPath $record.source }
    }
    @($backup | ForEach-Object { @{ source = $_.source; restored = if ($_.existed) { (Get-FileHash -LiteralPath $_.source).Hash -eq $_.hash } else { -not (Test-Path -LiteralPath $_.source) } } }) |
        ConvertTo-Json | Set-Content (Join-Path $evidence_root 'restore.json') -Encoding utf8
}
