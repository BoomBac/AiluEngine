param(
    [Parameter(Mandatory)][string]$EditorDirectory,
    [Parameter(Mandatory)][string]$ProjectFile,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateRange(1, 600)][int]$StartupTimeoutSeconds = 180,
    [switch]$ViewportOnly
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
    "$repo/imgui.ini", "$repo/ObjectDetailLayout.json", "$repo/Editor/dock_layout.json", "$project_directory/.ailu/editor_session.json",
    "$repo/render_graph.dot", "$repo/render_graph_timeline.dot", "$project_directory/Assets/scene/empty.almap"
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
$processes = @()
$driver_codes = @()
try {
    $phases = if ($ViewportOnly) { @('initial') } else { @('initial', 'restart') }
    foreach ($phase in $phases) {
        $phase_output = "$output_directory/$phase"
        New-Item -ItemType Directory -Path "$phase_output/logs" -Force | Out-Null
        $process = Start-Process -FilePath "$editor_directory/Editor.exe" `
            -ArgumentList ('"' + $project_file + '"') -WorkingDirectory $repo -WindowStyle Hidden -PassThru `
            -RedirectStandardOutput "$phase_output/logs/editor.out.log" -RedirectStandardError "$phase_output/logs/editor.err.log"
        $processes += $process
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
        if (-not $ready) { throw "Editor did not publish automation session ($phase, PID $($process.Id))." }
        $args = @('--project', ('"' + $project_directory + '"'), '--output', ('"' + $phase_output + '/run"'))
        if ($ViewportOnly) { $args += '--viewport-only' }
        elseif ($phase -eq 'initial') { $args += '--persist-write' } else { $args += @('--expect-mode', 'list') }
        $driver = Start-Process -FilePath 'python' -ArgumentList (@('"' + "$repo/Test/EditorAssetViewportAcceptance.py" + '"') + $args) `
            -Wait -PassThru -RedirectStandardOutput "$phase_output/logs/driver.out.log" `
            -RedirectStandardError "$phase_output/logs/driver.err.log"
        $driver_codes += $driver.ExitCode
        if (-not $process.WaitForExit(180000)) {
            $null = $process.CloseMainWindow()
            if (-not $process.WaitForExit(30000)) { throw 'Editor did not shut down normally.' }
        }
        if ($driver.ExitCode -ne 0) { throw "M6 driver failed during $phase with $($driver.ExitCode)." }
        if ($phase -eq 'initial' -and -not $ViewportOnly) {
            $saved_layout = "$output_directory/initial/dock_layout.json"
            Copy-Item -LiteralPath "$repo/Editor/dock_layout.json" -Destination $saved_layout
            $layout_document = Get-Content -LiteralPath $saved_layout -Raw | ConvertFrom-Json
            $asset_record = $layout_document._node_data | Where-Object { $_._type_id -eq 'Ailu::Editor::AssetBrowser' } | Select-Object -First 1
            if ($null -eq $asset_record -or [string]::IsNullOrEmpty($asset_record._window_state)) { throw 'AssetBrowser state missing from Dock layout.' }
            $asset_state = $asset_record._window_state | ConvertFrom-Json
            if (-not $asset_state._is_list_view) { throw "Grid/List preference did not persist as List: $($asset_record._window_state)" }
            Set-Content -LiteralPath "$output_directory/list-persistence.json" -Value '{"saved_list_mode":true}'
        }
    }
} finally {
    $env:AILU_EDITOR_UI_TEXTURE_CACHE = $original_cache
    foreach ($process in $processes) {
        if (-not $process.HasExited) { $null = $process.CloseMainWindow(); $process.WaitForExit(30000) | Out-Null }
    }
    if (Test-Path -LiteralPath "$repo/FileAppender_log.txt") { Copy-Item -LiteralPath "$repo/FileAppender_log.txt" -Destination "$output_directory/engine.log" }
    $restoration = @()
    foreach ($entry in $backups) {
        if ($entry.existed) { Copy-Item -LiteralPath $entry.backup -Destination $entry.source }
        elseif (Test-Path -LiteralPath $entry.source) { Remove-Item -LiteralPath $entry.source }
        try { $restored = (Get-FileHash -LiteralPath $entry.source).Hash -eq $entry.hash } catch { $restored = 'hash_unavailable' }
        $restoration += [pscustomobject]@{source=$entry.source; restored=$restored}
    }
    $restoration | ConvertTo-Json | Set-Content "$output_directory/restoration.json"
    [pscustomobject]@{driver_exit_codes=$driver_codes; editor_exit_codes=@($processes | ForEach-Object { $_.ExitCode })} |
        ConvertTo-Json | Set-Content "$output_directory/exit-codes.json"
}
