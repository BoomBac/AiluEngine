param(
    [Parameter(Mandatory = $true)][string]$Editor,
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$Scene,
    [Parameter(Mandatory = $true)][string]$McpDll,
    [Parameter(Mandatory = $true)][string]$Output
)

$ErrorActionPreference = 'Stop'
$projectInput = (Resolve-Path -LiteralPath $Project).Path
if (Test-Path -LiteralPath $projectInput -PathType Container) {
    $projectPath = $projectInput
    $projectFile = (Get-ChildItem -LiteralPath $projectInput -Filter *.ailuproject | Select-Object -First 1).FullName
} else {
    $projectFile = $projectInput
    $projectPath = Split-Path -Parent $projectFile
}
$mcpDll = (Resolve-Path -LiteralPath $McpDll).Path
New-Item -ItemType Directory -Force -Path $Output | Out-Null
$sessionPath = Join-Path $projectPath '.ailu/editor_session.json'
Remove-Item -LiteralPath $sessionPath -ErrorAction SilentlyContinue

$sceneFile = Join-Path $projectPath 'Assets/Scenes/Mario11.almap'
$sceneJson = Get-Content -LiteralPath $sceneFile -Raw | ConvertFrom-Json
$marioGuid = $null
$cameraGuid = $null
foreach ($entity in @($sceneJson._entities)) {
    $tag = $entity._tag_component
    if ($null -eq $tag) { continue }
    if ($tag._name -eq 'Mario') { $marioGuid = [string]$entity._entity_guid }
    if ($tag._name -eq 'Mario Main Camera') { $cameraGuid = [string]$entity._entity_guid }
}
if (-not $marioGuid) { throw 'Mario entity guid not found in the scene file' }
if (-not $cameraGuid) { throw 'Mario Main Camera entity guid not found in the scene file' }

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class MarioPlayNative {
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
}
"@

$editorProcess = $null
$mcpProcess = $null
$nextId = 1
function Invoke-Mcp([string]$method, $params) {
    $request = @{ jsonrpc = '2.0'; id = $script:nextId++; method = $method; params = $params }
    $mcpProcess.StandardInput.WriteLine(($request | ConvertTo-Json -Compress -Depth 60))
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
function Get-Position([string]$entityGuid) {
    $inspect = Call-Tool 'scene.inspect_entity' @{ entity_guid = $entityGuid }
    return @([double]$inspect.world_transform.position[0], [double]$inspect.world_transform.position[1])
}
function Send-Key([int]$virtualKey, [int]$milliseconds) {
    $hwnd = $editorProcess.MainWindowHandle
    [void][MarioPlayNative]::SetForegroundWindow($hwnd)
    [MarioPlayNative]::keybd_event([byte]$virtualKey, 0, 0, [UIntPtr]::Zero)
    [void][MarioPlayNative]::PostMessage($hwnd, 0x0100, [IntPtr]$virtualKey, [IntPtr]::Zero)
    Start-Sleep -Milliseconds $milliseconds
    [void][MarioPlayNative]::PostMessage($hwnd, 0x0101, [IntPtr]$virtualKey, [IntPtr]::Zero)
    [MarioPlayNative]::keybd_event([byte]$virtualKey, 0, 2, [UIntPtr]::Zero)
}
function Save-ViewCapture([string]$label) {
    $request = Call-Tool 'render.capture_view' @{ view_kind = 'game' }
    $captureId = [int]$request.capture_id
    $state = [string]$request.state
    for ($attempt = 0; $attempt -lt 300 -and $state -notin @('completed', 'failed', 'cancelled'); $attempt++) {
        Start-Sleep -Milliseconds 100
        $status = Call-Tool 'render.capture_view_status' @{ capture_id = $captureId }
        $state = [string]$status.state
    }
    if ($state -ne 'completed') { throw "capture '$label' ended as $state" }
    $read = Invoke-Mcp 'tools/call' @{ name = 'render.capture_view_read'; arguments = @{ capture_id = $captureId; max_bytes = 8388608 } }
    if ($read.result.isError -ne $false) { throw "capture read failed for '$label'" }
    $image = @($read.result.content | Where-Object { $_.type -eq 'image' })
    if ($image.Count -ne 1) { throw "capture '$label' returned no image" }
    $path = Join-Path $Output "$label.png"
    [IO.File]::WriteAllBytes($path, [Convert]::FromBase64String($image[0].data))
    return $path
}
function Get-BottomNonBlackRatio([string]$path) {
    Add-Type -AssemblyName System.Drawing
    $bitmap = [System.Drawing.Bitmap]::new($path)
    $start = [int]($bitmap.Height * 0.7)
    $samples = 0
    $nonBlack = 0
    for ($y = $start; $y -lt $bitmap.Height; $y += 4) {
        for ($x = 0; $x -lt $bitmap.Width; $x += 8) {
            $pixel = $bitmap.GetPixel($x, $y)
            $samples++
            if ($pixel.R -gt 8 -or $pixel.G -gt 8 -or $pixel.B -gt 8) { $nonBlack++ }
        }
    }
    $bitmap.Dispose()
    if ($samples -eq 0) { return 0.0 }
    return $nonBlack / $samples
}

try {
    $arguments = @("`"$projectFile`"", '--scene', $Scene, '--automation-grant=all', '--exit-after-frames', '20000')
    $editorProcess = Start-Process -FilePath $Editor -ArgumentList $arguments -PassThru `
        -RedirectStandardOutput (Join-Path $Output 'editor.log') -RedirectStandardError (Join-Path $Output 'editor.err.log')
    $deadline = [DateTime]::UtcNow.AddSeconds(120)
    while (-not (Test-Path -LiteralPath $sessionPath)) {
        if ([DateTime]::UtcNow -gt $deadline) { throw 'Editor session file was not created.' }
        if ($editorProcess.HasExited) { throw "Editor exited before creating a session (code $($editorProcess.ExitCode))." }
        Start-Sleep -Milliseconds 250
    }
    Start-Sleep -Milliseconds 1200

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
    Start-Sleep -Milliseconds 800
    $null = Call-Tool 'editor.activate_panel' @{ type_name = 'Ailu::Editor::GameView' }
    Start-Sleep -Milliseconds 600

    $editCapture = Save-ViewCapture 'level-edit'
    $editBottom = Get-BottomNonBlackRatio $editCapture
    if ($editBottom -lt 0.5) { throw "edit-mode GameView lower region is black (ratio=$editBottom)" }

    $play = Call-Tool 'editor.play_mode' @{ action = 'play' }
    if ($play.play_mode -ne $true) { throw 'editor.play_mode did not enter Play mode' }
    Start-Sleep -Milliseconds 1800

    $start = Get-Position $marioGuid
    $startX = $start[0]
    $startY = $start[1]
    $playStart = Save-ViewCapture 'play-start'

    [void][MarioPlayNative]::SetForegroundWindow($editorProcess.MainWindowHandle)
    Start-Sleep -Milliseconds 250
    Send-Key 0x44 1000   # D
    Start-Sleep -Milliseconds 300
    $afterMove = Get-Position $marioGuid
    $afterMoveX = $afterMove[0]
    $playMove = Save-ViewCapture 'play-move'

    Send-Key 0x20 120    # Space
    Start-Sleep -Milliseconds 260
    $afterJump = Get-Position $marioGuid
    $jumpY = $afterJump[1]
    $playJump = Save-ViewCapture 'play-jump'
    Start-Sleep -Milliseconds 900
    $afterLand = Get-Position $marioGuid
    $landY = $afterLand[1]

    $camera = Get-Position $cameraGuid
    $cameraX = $camera[0]
    $playFinal = Save-ViewCapture 'play-final'
    $playBottom = Get-BottomNonBlackRatio $playFinal
    if ($playBottom -lt 0.5) { throw "Play-mode GameView lower region is black (ratio=$playBottom)" }

    $moved = $afterMoveX - $startX
    $jumped = $jumpY - $afterMove[1]
    if ($moved -lt 0.2) { throw "Mario did not move: start=$startX after=$afterMoveX" }
    if ($jumpY -lt 0.6) { throw "Mario jump did not raise y (y=$jumpY)" }
    if ($cameraX -lt ($startX + 0.1)) { throw "camera did not follow Mario: camera_x=$cameraX start_x=$startX" }

    $stop = Call-Tool 'editor.play_mode' @{ action = 'stop' }
    if ($stop.play_mode -ne $false) { throw 'editor.play_mode stop did not leave Play mode' }

    # Regression: Play -> Stop -> Play. Re-entering Play used to push a second instance of the same
    # input context, so action maps were updated twice per frame and InputAction::ResetFrameState()
    # cleared the per-frame edges; jump (WasPerformedThisFrame) became a no-op on the second Play.
    Start-Sleep -Milliseconds 700
    $replay = Call-Tool 'editor.play_mode' @{ action = 'play' }
    if ($replay.play_mode -ne $true) { throw 'second editor.play_mode play did not enter Play mode' }
    Start-Sleep -Milliseconds 1400
    $secondStart = Get-Position $marioGuid
    Send-Key 0x20 120
    Start-Sleep -Milliseconds 260
    $secondPeak = Get-Position $marioGuid
    $secondJump = $secondPeak[1] - $secondStart[1]
    $null = Call-Tool 'editor.play_mode' @{ action = 'stop' }
    if ($secondJump -lt 0.6) { throw "second Play jump did not raise y (rise=$secondJump); input context state leaked across Play sessions" }

    $report = [pscustomobject]@{
        schema_version = 1
        status = 'passed'
        scene = $Scene
        mario_guid = $marioGuid
        start_x = $startX
        start_y = $startY
        after_move_x = $afterMoveX
        moved_delta = $moved
        jump_y = $jumpY
        land_y = $landY
        camera_x = $cameraX
        second_play_jump_rise = $secondJump
        edit_bottom_nonblack_ratio = $editBottom
        play_bottom_nonblack_ratio = $playBottom
        captures = @{
            edit = $editCapture
            play_start = $playStart
            play_move = $playMove
            play_jump = $playJump
            play_final = $playFinal
        }
    }
    [IO.File]::WriteAllText((Join-Path $Output 'play-report.json'), ($report | ConvertTo-Json -Depth 10))
    Write-Output "Mario PlayModeSmoke: PASS moved=$moved jump_y=$jumpY camera_x=$cameraX second_play_jump=$secondJump"
    Write-Output "captures=$editCapture;$playFinal"

    $mcpProcess.StandardInput.Close()
    $mcpProcess.WaitForExit(10000) | Out-Null
}
finally {
    if ($mcpProcess -and -not $mcpProcess.HasExited) { try { Stop-Process -Id $mcpProcess.Id -Force } catch {} }
    Get-Process Editor -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    if ($editorProcess -and -not $editorProcess.HasExited) { try { Stop-Process -Id $editorProcess.Id -Force } catch {} }
}
