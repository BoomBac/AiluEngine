param(
    [Parameter(Mandatory)][string]$EditorDirectory,
    [Parameter(Mandatory)][string]$ProjectFile,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateRange(1, 600)][int]$StartupTimeoutSeconds = 180
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$editor_directory = (Resolve-Path -LiteralPath $EditorDirectory).Path
$project_file = [IO.Path]::GetFullPath($ProjectFile)
$project_directory = Split-Path $project_file -Parent
$output_directory = [IO.Path]::GetFullPath($OutputDirectory)
if (Test-Path -LiteralPath $output_directory) { throw 'Use a fresh output directory.' }
New-Item -ItemType Directory -Path "$output_directory/logs" -Force | Out-Null

$sources = @(
    "$repo/Editor/EditorConfig.json", "$repo/Editor/Res/UI/main_widget.json",
    "$repo/FileAppender_log.txt", "$repo/imgui.ini", "$repo/ObjectDetailLayout.json",
    "$project_directory/.ailu/editor_session.json", "$repo/Editor/dock_layout.json",
    "$repo/render_graph.dot", "$repo/render_graph_timeline.dot"
)
$backups = @()
foreach ($source in $sources) {
    $existed = Test-Path -LiteralPath $source
    $backup = "$output_directory/backup/$($backups.Count).bin"
    New-Item -ItemType Directory -Path (Split-Path $backup -Parent) -Force | Out-Null
    $hash = $null
    if ($existed) {
        Copy-Item -LiteralPath $source -Destination $backup
        $hash = (Get-FileHash -LiteralPath $source).Hash
    }
    $backups += [pscustomobject]@{source=$source; backup=$backup; existed=$existed; hash=$hash}
}
$backups | ConvertTo-Json | Set-Content "$output_directory/backups.json"
$editor_hash = (Get-FileHash -LiteralPath "$editor_directory/Editor.exe").Hash
[pscustomobject]@{executable="$editor_directory/Editor.exe"; sha256=$editor_hash} |
    ConvertTo-Json | Set-Content "$output_directory/binary-hash.json"

$original_pid = $env:AILU_EXPECTED_EDITOR_PID
$original_cache = $env:AILU_EDITOR_UI_TEXTURE_CACHE
$sessions = @()
try {
    $env:AILU_EDITOR_UI_TEXTURE_CACHE = '2'
    foreach ($phase in @('fresh', 'existing', 'reset')) {
        if ($phase -eq 'fresh') {
            # A missing dock_layout.json exercises the code-built B-1 default path.
            if (Test-Path -LiteralPath "$repo/Editor/dock_layout.json") {
                Remove-Item -LiteralPath "$repo/Editor/dock_layout.json"
            }
        }
        $session_output = "$output_directory/$phase"
        $process = Start-Process -FilePath "$editor_directory/Editor.exe" `
            -ArgumentList ('"' + $project_file + '"') -WorkingDirectory $repo -WindowStyle Hidden -PassThru `
            -RedirectStandardOutput "$output_directory/logs/$phase.out.log" `
            -RedirectStandardError "$output_directory/logs/$phase.err.log"
        $env:AILU_EXPECTED_EDITOR_PID = [string]$process.Id
        $ready = $false
        for ($attempt = 0; $attempt -lt $StartupTimeoutSeconds; ++$attempt) {
            Start-Sleep -Seconds 1
            if ($process.HasExited) { break }
            $session_path = "$project_directory/.ailu/editor_session.json"
            if (Test-Path -LiteralPath $session_path) {
                $session = Get-Content -LiteralPath $session_path -Raw | ConvertFrom-Json
                if ($session.pid -eq $process.Id) { $ready = $true; break }
            }
        }
        if (-not $ready) { throw "Editor ($phase) did not publish its automation session." }
        $driver = Start-Process -FilePath 'python' -ArgumentList @(
            ('"' + "$repo/Test/EditorWorkspaceAcceptance.py" + '"'),
            '--project', ('"' + $project_directory + '"'),
            '--output', ('"' + $session_output + '"'),
            '--phase', $phase) -Wait -PassThru `
            -RedirectStandardOutput "$output_directory/logs/$phase.driver.out.log" `
            -RedirectStandardError "$output_directory/logs/$phase.driver.err.log"
        $driver_code = $driver.ExitCode
        if (-not $process.WaitForExit(180000)) {
            Stop-Process -Id $process.Id
            throw "Editor ($phase) did not exit after WM_CLOSE."
        }
        $sessions += [pscustomobject]@{
            phase=$phase; pid=$process.Id; driver_exit=$driver_code;
            editor_exit=$process.ExitCode; result="$session_output/result.json";
            layout_hash=(Get-FileHash -LiteralPath "$repo/Editor/dock_layout.json").Hash
        }
        Copy-Item -LiteralPath "$repo/Editor/dock_layout.json" -Destination "$output_directory/layout_after_$phase.json" -Force
        if ($phase -eq 'fresh') {
            # Restore the user layout before the next phase so "existing layout survives" is meaningful.
            $layout_entry = $backups | Where-Object { $_.source -like '*dock_layout.json' } | Select-Object -First 1
            if ($layout_entry.existed) {
                Copy-Item -LiteralPath $layout_entry.backup -Destination "$repo/Editor/dock_layout.json" -Force
            } elseif (Test-Path -LiteralPath "$repo/Editor/dock_layout.json") {
                Remove-Item -LiteralPath "$repo/Editor/dock_layout.json"
            }
        }
        if ($driver_code -ne 0) { throw "Driver ($phase) failed with $driver_code." }
    }
} finally {
    $env:AILU_EXPECTED_EDITOR_PID = $original_pid
    $env:AILU_EDITOR_UI_TEXTURE_CACHE = $original_cache
    if (Test-Path -LiteralPath "$repo/FileAppender_log.txt") {
        try { Copy-Item -LiteralPath "$repo/FileAppender_log.txt" -Destination "$output_directory/engine.log" }
        catch { "engine log copy failed: $_" | Set-Content "$output_directory/engine-log-copy-error.txt" }
    }
    $restoration = @()
    foreach ($entry in $backups) {
        if ($entry.existed) { Copy-Item -LiteralPath $entry.backup -Destination $entry.source }
        elseif (Test-Path -LiteralPath $entry.source) { Remove-Item -LiteralPath $entry.source }
        try {
            $restored = (Get-FileHash -LiteralPath $entry.source).Hash -eq $entry.hash
        } catch {
            $restored = 'hash_unavailable'
        }
        $restoration += [pscustomobject]@{source=$entry.source; restored=$restored}
    }
    $restoration | ConvertTo-Json | Set-Content "$output_directory/restoration.json"
    $sessions | ConvertTo-Json | Set-Content "$output_directory/sessions.json"
    $reset_result = "$output_directory/existing/result.json"
    if (Test-Path -LiteralPath $reset_result) {
        $backup_path = (Get-Content -LiteralPath $reset_result -Raw | ConvertFrom-Json).reset_backup_path
        if ($backup_path -and (Test-Path -LiteralPath $backup_path)) {
            Move-Item -LiteralPath $backup_path -Destination $output_directory
        }
    }
}
