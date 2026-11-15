param(
    [Parameter(Mandatory = $true)][string]$Editor,
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$Scene,
    [Parameter(Mandatory = $true)][string]$McpDll,
    [Parameter(Mandatory = $true)][string]$Output
)

$ErrorActionPreference = 'Stop'
$editor = (Resolve-Path -LiteralPath $Editor).Path
$projectInput = (Resolve-Path -LiteralPath $Project).Path
$projectPath = $projectInput
if (Test-Path -LiteralPath $projectInput -PathType Container) {
    $projectFile = Get-ChildItem -LiteralPath $projectInput -Filter *.ailuproject | Select-Object -First 1
    if (-not $projectFile) { throw 'Project directory has no .ailuproject file.' }
    $projectFile = $projectFile.FullName
} else {
    $projectFile = $projectInput
    $projectPath = Split-Path -Parent $projectFile
}
$mcpDll = (Resolve-Path -LiteralPath $McpDll).Path
New-Item -ItemType Directory -Force -Path $Output | Out-Null
$sessionPath = Join-Path $projectPath '.ailu/editor_session.json'
Remove-Item -LiteralPath $sessionPath -ErrorAction SilentlyContinue

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class AiluPlayNative {
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
}
"@

$editorProcess = $null
$mcpProcess = $null
$nextId = 1
function Invoke-Mcp([string]$method, $params) {
    $request = @{ jsonrpc = '2.0'; id = $script:nextId++; method = $method; params = $params }
    $mcpProcess.StandardInput.WriteLine(($request | ConvertTo-Json -Compress -Depth 40))
    $line = $mcpProcess.StandardOutput.ReadLine()
    if ($line -eq $null) { throw "MCP closed stdout while handling $method." }
    return ($line | ConvertFrom-Json)
}
function Call-Tool([string]$name, $arguments) {
    $response = Invoke-Mcp 'tools/call' @{ name = $name; arguments = $arguments }
    if ($response.result.isError -ne $false) {
        throw "$name failed: $($response.result.content[0].text)"
    }
    return ($response.result.content[0].text | ConvertFrom-Json)
}
function Get-PlayerX([string]$entityGuid) {
    $inspect = Call-Tool 'scene.inspect_entity' @{ entity_guid = $entityGuid }
    return [double]$inspect.world_transform.position[0]
}
function Send-Key([int]$virtualKey, [int]$milliseconds) {
    $hwnd = $editorProcess.MainWindowHandle
    [void][AiluPlayNative]::SetForegroundWindow($hwnd)
    [AiluPlayNative]::keybd_event([byte]$virtualKey, 0, 0, [UIntPtr]::Zero)
    [void][AiluPlayNative]::PostMessage($hwnd, 0x0100, [IntPtr]$virtualKey, [IntPtr]::Zero)
    Start-Sleep -Milliseconds $milliseconds
    [void][AiluPlayNative]::PostMessage($hwnd, 0x0101, [IntPtr]$virtualKey, [IntPtr]::Zero)
    [AiluPlayNative]::keybd_event([byte]$virtualKey, 0, 2, [UIntPtr]::Zero)
}

try {
    $arguments = @("`"$projectFile`"", '--scene', $Scene, '--automation-grant=all', '--exit-after-frames', '12000')
    $editorLog = Join-Path $Output 'editor.log'
    $editorProcess = Start-Process -FilePath $editor -ArgumentList $arguments -PassThru `
        -RedirectStandardOutput $editorLog -RedirectStandardError "$Output/editor.err.log"
    $deadline = [DateTime]::UtcNow.AddSeconds(60)
    while (-not (Test-Path -LiteralPath $sessionPath)) {
        if ([DateTime]::UtcNow -gt $deadline) { throw 'Editor session file was not created.' }
        if ($editorProcess.HasExited) { throw "Editor exited before creating a session (code $($editorProcess.ExitCode))." }
        Start-Sleep -Milliseconds 200
    }
    Start-Sleep -Milliseconds 750

    $psi = [System.Diagnostics.ProcessStartInfo]::new()
    $psi.FileName = 'dotnet'
    $psi.ArgumentList.Add($mcpDll)
    $psi.ArgumentList.Add('--project')
    $psi.ArgumentList.Add($projectPath)
    $psi.WorkingDirectory = (Split-Path -Parent $mcpDll)
    $psi.UseShellExecute = $false
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $mcpProcess = [System.Diagnostics.Process]::Start($psi)

    $null = Invoke-Mcp 'initialize' @{}
    $observed = Call-Tool 'editor.observe' @{ max_entities = 128; max_logs = 8 }
    $player = @($observed.entities | Where-Object { $_.name -eq 'Player' }) | Select-Object -First 1
    if (-not $player) { throw 'saved M6 scene has no Player entity' }
    $scoreBar = @($observed.entities | Where-Object { $_.name -eq 'ScoreBarFill' }) | Select-Object -First 1
    if (-not $scoreBar) { throw 'saved M6 scene has no ScoreBarFill entity' }
    $null = Call-Tool 'editor.activate_panel' @{ type_name = 'Ailu::Editor::GameView' }
    $play = Call-Tool 'editor.play_mode' @{ action = 'play' }
    if ($play.play_mode -ne $true) { throw 'editor.play_mode did not enter Play mode' }
    Start-Sleep -Milliseconds 1200

    $startX = Get-PlayerX $player.guid
    [void][AiluPlayNative]::SetForegroundWindow($editorProcess.MainWindowHandle)
    Start-Sleep -Milliseconds 300
    $foreground = [AiluPlayNative]::GetForegroundWindow()
    Send-Key 0x44 900   # D
    Start-Sleep -Milliseconds 250
    $afterMoveX = Get-PlayerX $player.guid

    Send-Key 0x20 120   # Space
    Start-Sleep -Milliseconds 120
    $afterFire = Call-Tool 'editor.observe' @{ max_entities = 128; max_logs = 8 }
    $projectileCount = @($afterFire.entities | Where-Object { $_.name -eq 'Projectile' }).Count
    Start-Sleep -Milliseconds 600
    $barInspect = Call-Tool 'scene.inspect_entity' @{ entity_guid = $scoreBar.guid }
    $barScale = [double]$barInspect.world_transform.scale[0]
    $fireWorked = ($projectileCount -ge 1) -or ($barScale -gt 0.1)

    $chrome = Call-Tool 'editor.chrome' @{}
    [IO.File]::WriteAllText((Join-Path $Output 'chrome-play.json'), ($chrome | ConvertTo-Json -Depth 40))
    $mainCamera = Call-Tool 'editor.main_camera' @{}

    $viewCapture = Call-Tool 'render.capture_view' @{ view_kind = 'game' }
    $viewCaptureId = [int]$viewCapture.capture_id
    $viewCaptureState = [string]$viewCapture.state
    for ($attempt = 0; $attempt -lt 300 -and $viewCaptureState -ne 'completed'; $attempt++) {
        Start-Sleep -Milliseconds 100
        $viewCaptureStatus = Call-Tool 'render.capture_view_status' @{ capture_id = $viewCaptureId }
        $viewCaptureState = [string]$viewCaptureStatus.state
        if ($viewCaptureState -in @('failed', 'cancelled')) { break }
    }
    if ($viewCaptureState -eq 'completed') {
        $read = Invoke-Mcp 'tools/call' @{ name = 'render.capture_view_read'; arguments = @{ capture_id = $viewCaptureId; max_bytes = 8388608 } }
        if ($read.result.isError -eq $false) {
            $image = @($read.result.content | Where-Object { $_.type -eq 'image' })
            if ($image.Count -eq 1) {
                [IO.File]::WriteAllBytes((Join-Path $Output 'play-gameview.png'), [Convert]::FromBase64String($image[0].data))
            }
        }
    }

    # Guard against the orthographic-camera fog regression: the GameView render target
    # must not lose its lower region (previously height fog multiplied it to black).
    $gameViewPath = Join-Path $Output 'play-gameview.png'
    if ($viewCaptureState -ne 'completed' -or -not (Test-Path -LiteralPath $gameViewPath)) {
        throw "GameView capture failed (state=$viewCaptureState)"
    }
    Add-Type -AssemblyName System.Drawing
    $bitmap = [System.Drawing.Bitmap]::new($gameViewPath)
    $bottomStart = [int]($bitmap.Height * 0.7)
    $bottomSamples = 0
    $bottomNonBlack = 0
    for ($y = $bottomStart; $y -lt $bitmap.Height; $y += 4) {
        for ($x = 0; $x -lt $bitmap.Width; $x += 8) {
            $pixel = $bitmap.GetPixel($x, $y)
            $bottomSamples++
            if ($pixel.R -gt 8 -or $pixel.G -gt 8 -or $pixel.B -gt 8) { $bottomNonBlack++ }
        }
    }
    $bitmap.Dispose()
    $bottomNonBlackRatio = if ($bottomSamples -gt 0) { $bottomNonBlack / $bottomSamples } else { 0.0 }
    if ($bottomNonBlackRatio -lt 0.5) {
        throw "GameView lower region is black (non-black ratio=$bottomNonBlackRatio); orthographic volumetric fog regression"
    }

    $captureDir = Join-Path $Output 'play-capture'
    if (Test-Path -LiteralPath $captureDir) {
        Remove-Item -LiteralPath $captureDir -Recurse -Force
    }
    New-Item -ItemType Directory -Force -Path $captureDir | Out-Null
    $null = Call-Tool 'render.capture_window' @{ output_directory = $captureDir }
    $captureState = 'waiting'
    for ($attempt = 0; $attempt -lt 300; $attempt++) {
        Start-Sleep -Milliseconds 150
        $captureStatus = Call-Tool 'render.capture_status' @{}
        $captureState = [string]$captureStatus.state
        if ($captureState -eq 'completed') { break }
        if ($captureState -in @('failed', 'cancelled')) { break }
    }
    $capturePath = @(Get-ChildItem -LiteralPath $captureDir -Filter *.png -Recurse |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1)[0].FullName
    if (-not $capturePath) { throw 'play-mode window capture produced no PNG' }

    $stop = Call-Tool 'editor.play_mode' @{ action = 'stop' }
    if ($stop.play_mode -ne $false) { throw 'editor.play_mode stop did not leave Play mode' }

    $moved = $afterMoveX - $startX
    $report = [pscustomobject]@{
        schema_version = 1
        status = if ($moved -ge 0.2 -and $fireWorked) { 'passed' } else { 'failed' }
        mode = 'editor-play-mode'
        player_guid = $player.guid
        start_x = $startX
        after_move_x = $afterMoveX
        moved_delta = $moved
        projectiles_after_fire = $projectileCount
        bar_scale_after_fire = $barScale
        fire_worked = $fireWorked
        capture = $capturePath
        input_asset = 'project://Input/M6InputActions.alasset'
        foreground_matches_editor = ($foreground -eq $editorProcess.MainWindowHandle)
        camera_output_width = $mainCamera.output_width
        camera_output_height = $mainCamera.output_height
        camera_render_width = $mainCamera.render_width
        camera_render_height = $mainCamera.render_height
        gameview_bottom_nonblack_ratio = $bottomNonBlackRatio
    }
    [IO.File]::WriteAllText((Join-Path $Output 'play-report.json'), ($report | ConvertTo-Json -Depth 10))
    if ($moved -lt 0.2) {
        throw "Play-mode D input did not move the player: start=$startX after=$afterMoveX (focus or binding failed)"
    }
    if (-not $fireWorked) {
        throw "Play-mode Space input did not fire (projectiles=$projectileCount bar=$barScale)"
    }

    $mcpProcess.StandardInput.Close()
    $mcpProcess.WaitForExit(15000) | Out-Null
    Write-Output 'M6 PlayModeSmoke: PASS'
    Write-Output "start_x=$startX after_move_x=$afterMoveX projectiles=$projectileCount capture=$capturePath"
}
finally {
    if ($mcpProcess -and -not $mcpProcess.HasExited) {
        try { Stop-Process -Id $mcpProcess.Id -Force } catch {}
    }
    if ($editorProcess -and -not $editorProcess.HasExited) {
        try { $editorProcess.CloseMainWindow() | Out-Null } catch {}
        if (-not $editorProcess.WaitForExit(10000)) {
            try { Stop-Process -Id $editorProcess.Id -Force } catch {}
        }
    }
}
