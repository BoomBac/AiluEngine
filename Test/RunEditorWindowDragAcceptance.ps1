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
    "$repo/Editor/EditorConfig.json", "$repo/Editor/Res/UI/main_widget.json", "$repo/FileAppender_log.txt",
    "$repo/imgui.ini", "$repo/Editor/dock_layout.json", "$project_directory/.ailu/editor_session.json",
    "$repo/render_graph.dot", "$repo/render_graph_timeline.dot"
)
$backups = @()
foreach ($source in $sources) {
    $existed = Test-Path -LiteralPath $source
    $backup = "$output_directory/backup/$($backups.Count).bin"
    New-Item -ItemType Directory -Path (Split-Path $backup -Parent) -Force | Out-Null
    $hash = $null
    if ($existed) { Copy-Item -LiteralPath $source -Destination $backup; $hash = (Get-FileHash -LiteralPath $source).Hash }
    $backups += [pscustomobject]@{source=$source; backup=$backup; existed=$existed; hash=$hash}
}
$backups | ConvertTo-Json | Set-Content "$output_directory/backups.json"
$original_cache = $env:AILU_EDITOR_UI_TEXTURE_CACHE
$process = $null
$driver_code = $null
try {
    $process = Start-Process -FilePath "$editor_directory/Editor.exe" `
        -ArgumentList ('"' + $project_file + '"') -WorkingDirectory $repo -PassThru `
        -RedirectStandardOutput "$output_directory/logs/editor.out.log" -RedirectStandardError "$output_directory/logs/editor.err.log"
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
    if (-not $ready) { throw "Editor did not publish automation session (PID $($process.Id))." }
    $driver = Start-Process -FilePath 'python' `
        -ArgumentList @('"' + "$repo/Test/EditorWindowDragAcceptance.py" + '"', '--project', ('"' + $project_directory + '"'), '--output', ('"' + "$output_directory/run" + '"')) `
        -Wait -PassThru -RedirectStandardOutput "$output_directory/logs/driver.out.log" `
        -RedirectStandardError "$output_directory/logs/driver.err.log"
    $driver_code = $driver.ExitCode
    if (-not $process.WaitForExit(180000)) {
        $null = $process.CloseMainWindow()
        if (-not $process.WaitForExit(30000)) { throw 'Editor did not shut down normally.' }
    }
    if ($driver_code -ne 0) { throw "Window drag driver failed with exit code $driver_code." }
} finally {
    $env:AILU_EDITOR_UI_TEXTURE_CACHE = $original_cache
    if ($null -ne $process -and -not $process.HasExited) { $null = $process.CloseMainWindow(); $process.WaitForExit(30000) | Out-Null }
    if (Test-Path -LiteralPath "$repo/FileAppender_log.txt") { Copy-Item -LiteralPath "$repo/FileAppender_log.txt" -Destination "$output_directory/engine.log" }
    $restoration = @()
    foreach ($entry in $backups) {
        if ($entry.existed) { Copy-Item -LiteralPath $entry.backup -Destination $entry.source }
        elseif (Test-Path -LiteralPath $entry.source) { Remove-Item -LiteralPath $entry.source }
        try { $restored = (Get-FileHash -LiteralPath $entry.source).Hash -eq $entry.hash } catch { $restored = 'hash_unavailable' }
        $restoration += [pscustomobject]@{source=$entry.source; restored=$restored}
    }
    $restoration | ConvertTo-Json | Set-Content "$output_directory/restoration.json"
    [pscustomobject]@{driver_exit_code=$driver_code; editor_exit_code=$(if ($null -ne $process) { $process.ExitCode })} |
        ConvertTo-Json | Set-Content "$output_directory/exit-codes.json"
}
