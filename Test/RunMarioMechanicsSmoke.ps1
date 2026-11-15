param(
    [Parameter(Mandatory = $true)][string]$Editor,
    [Parameter(Mandatory = $true)][string]$Project,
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

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class MarioMechanicsNative {
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
}
"@

$script:nextId = 1
function Invoke-Mcp([string]$method, $params) {
    $request = @{ jsonrpc = '2.0'; id = $script:nextId++; method = $method; params = $params }
    $script:mcpProcess.StandardInput.WriteLine(($request | ConvertTo-Json -Compress -Depth 60))
    $line = $script:mcpProcess.StandardOutput.ReadLine()
    if ($line -eq $null) { throw "MCP closed stdout while handling $method." }
    return ($line | ConvertFrom-Json)
}
function Call-Tool([string]$name, $arguments) {
    $response = Invoke-Mcp 'tools/call' @{ name = $name; arguments = $arguments }
    if ($response.result.isError -ne $false) { throw "$name failed: $($response.result.content[0].text)" }
    return ($response.result.content[0].text | ConvertFrom-Json)
}
function Send-Key([int]$virtualKey, [int]$milliseconds) {
    $hwnd = $script:editorProcess.MainWindowHandle
    [void][MarioMechanicsNative]::SetForegroundWindow($hwnd)
    [MarioMechanicsNative]::keybd_event([byte]$virtualKey, 0, 0, [UIntPtr]::Zero)
    [void][MarioMechanicsNative]::PostMessage($hwnd, 0x0100, [IntPtr]$virtualKey, [IntPtr]::Zero)
    Start-Sleep -Milliseconds $milliseconds
    [void][MarioMechanicsNative]::PostMessage($hwnd, 0x0101, [IntPtr]$virtualKey, [IntPtr]::Zero)
    [MarioMechanicsNative]::keybd_event([byte]$virtualKey, 0, 2, [UIntPtr]::Zero)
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
function Get-SpriteState([string]$entityGuid) {
    $inspect = Call-Tool 'scene.inspect_entity' @{ entity_guid = $entityGuid; include_properties = $true }
    $component = @($inspect.components | Where-Object { $_.type -eq 'Ailu.ECS.SpriteRendererComponent' })[0]
    if ($null -eq $component) { return @{ guid = ''; visible = $false } }
    $properties = $component.properties
    return @{
        guid = [string]$properties._sprite_guid
        visible = [bool]$properties._visible
    }
}

function Run-SceneCase([string]$name, [string]$action) {
    $sceneUri = "project://Scenes/$name.almap"
    $sceneFile = Join-Path $projectPath "Assets/Scenes/$name.almap"
    if (-not (Test-Path -LiteralPath $sceneFile)) { throw "missing test scene $sceneFile" }
    $sceneJson = Get-Content -LiteralPath $sceneFile -Raw | ConvertFrom-Json
    $byName = @{}
    foreach ($entity in @($sceneJson._entities)) {
        $tag = $entity._tag_component
        if ($null -ne $tag) { $byName[[string]$tag._name] = $entity }
    }
    $marioGuid = [string]$byName['Mario']._entity_guid
    $coinBoxGuid = [string]$byName['CoinBox0']._entity_guid
    $hudDigit1Guid = [string]$byName['HudCoinDigit1']._entity_guid
    $goomba0Guid = [string]$byName['Goomba0']._entity_guid
    $flagGuid = [string]$byName['Flag']._entity_guid
    $courseClearGuid = [string]$byName['HudCourseClear']._entity_guid
    $templateEmpty = [string]$byName['TplCoinBoxEmpty']._sprite_renderer_component._sprite_guid
    $templateDigit1 = [string]$byName['TplDigit1']._sprite_renderer_component._sprite_guid
    $templateGoombaFlat = [string]$byName['TplGoombaFlat']._sprite_renderer_component._sprite_guid
    $templateFlagOff = [string]$byName['TplFlagOff']._sprite_renderer_component._sprite_guid

    $sessionPath = Join-Path $projectPath '.ailu/editor_session.json'
    Remove-Item -LiteralPath $sessionPath -ErrorAction SilentlyContinue
    $editorArgs = @("`"$projectFile`"", '--scene', $sceneUri, '--automation-grant=all', '--exit-after-frames', '12000')
    $caseOutput = Join-Path $Output $name
    New-Item -ItemType Directory -Force -Path $caseOutput | Out-Null
    $script:editorProcess = Start-Process -FilePath $Editor -ArgumentList $editorArgs -PassThru `
        -RedirectStandardOutput (Join-Path $caseOutput 'editor.log') -RedirectStandardError (Join-Path $caseOutput 'editor.err.log')
    $deadline = [DateTime]::UtcNow.AddSeconds(120)
    while (-not (Test-Path -LiteralPath $sessionPath)) {
        if ([DateTime]::UtcNow -gt $deadline) { throw "Editor session file was not created for $name" }
        if ($script:editorProcess.HasExited) { throw "Editor exited before session for $name (code $($script:editorProcess.ExitCode))" }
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
    $script:mcpProcess = [System.Diagnostics.Process]::Start($psi)

    try {
        $null = Invoke-Mcp 'initialize' @{}
        Start-Sleep -Milliseconds 800
        $null = Call-Tool 'editor.activate_panel' @{ type_name = 'Ailu::Editor::GameView' }
        Start-Sleep -Milliseconds 400
        $play = Call-Tool 'editor.play_mode' @{ action = 'play' }
        if ($play.play_mode -ne $true) { throw "play mode did not start for $name" }
        Start-Sleep -Milliseconds 1400

        if ($action -eq 'coin') {
            Send-Key 0x20 450
            Start-Sleep -Milliseconds 750
        } elseif ($action -eq 'stomp') {
            Start-Sleep -Milliseconds 1600
        } elseif ($action -eq 'flag') {
            Send-Key 0x44 700
            Start-Sleep -Milliseconds 600
        }

        $capture = Save-ViewCapture "mechanics-$name"
        $checks = @()
        if ($action -eq 'coin') {
            $box = Get-SpriteState $coinBoxGuid
            $digit = Get-SpriteState $hudDigit1Guid
            $checks += @{ name = 'coin_box_empty'; actual = $box.guid; expected = $templateEmpty; pass = ($box.guid -eq $templateEmpty) }
            $checks += @{ name = 'hud_digit_1'; actual = $digit.guid; expected = $templateDigit1; pass = ($digit.guid -eq $templateDigit1) }
        } elseif ($action -eq 'stomp') {
            $goomba = Get-SpriteState $goomba0Guid
            $digit = Get-SpriteState $hudDigit1Guid
            $checks += @{ name = 'goomba_flat'; actual = $goomba.guid; expected = $templateGoombaFlat; pass = ($goomba.guid -eq $templateGoombaFlat) }
            $checks += @{ name = 'hud_digit_1'; actual = $digit.guid; expected = $templateDigit1; pass = ($digit.guid -eq $templateDigit1) }
            # Let the corpse timer expire (0.45 s) so the controller hides the walker and drops the
            # entity reference; a stale reference used to raise "attempt to index a nil value" here.
            Start-Sleep -Milliseconds 900
            $corpse = Get-SpriteState $goomba0Guid
            $logState = Call-Tool 'editor.observe' @{ max_logs = 50; max_entities = 1 }
            $luaErrors = @($logState.logs | Where-Object {
                    $_.level -eq 'error' -and ([string]$_.message) -match 'MarioLevel\.lua'
                })
            $checks += @{ name = 'corpse_hidden'; actual = $corpse.visible; expected = $false; pass = ($corpse.visible -eq $false) }
            $checks += @{ name = 'no_lua_error'; actual = $luaErrors.Count; expected = 0; pass = ($luaErrors.Count -eq 0) }
        } elseif ($action -eq 'flag') {
            $flag = Get-SpriteState $flagGuid
            $clear = Get-SpriteState $courseClearGuid
            $checks += @{ name = 'flag_off'; actual = $flag.guid; expected = $templateFlagOff; pass = ($flag.guid -eq $templateFlagOff) }
            $checks += @{ name = 'course_clear_visible'; actual = $clear.visible; expected = $true; pass = ($clear.visible -eq $true) }
        }

        $mario = Call-Tool 'scene.inspect_entity' @{ entity_guid = $marioGuid }
        $marioX = [double]$mario.world_transform.position[0]
        $marioY = [double]$mario.world_transform.position[1]
        $null = Call-Tool 'editor.play_mode' @{ action = 'stop' }
        $passed = ($checks | Where-Object { -not $_.pass }).Count -eq 0
        return [pscustomobject]@{
            scene = $name
            action = $action
            status = if ($passed) { 'passed' } else { 'failed' }
            checks = $checks
            mario_x = $marioX
            mario_y = $marioY
            capture = $capture
        }
    } finally {
        if ($script:mcpProcess -and -not $script:mcpProcess.HasExited) {
            try { Stop-Process -Id $script:mcpProcess.Id -Force } catch {}
        }
        Get-Process Editor -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
        if ($script:editorProcess -and -not $script:editorProcess.HasExited) {
            try { Stop-Process -Id $script:editorProcess.Id -Force } catch {}
        }
    }
}

$cases = @(
    (Run-SceneCase 'Mario11CoinTest' 'coin'),
    (Run-SceneCase 'Mario11StompTest' 'stomp'),
    (Run-SceneCase 'Mario11FlagTest' 'flag')
)
$report = [pscustomobject]@{
    schema_version = 1
    status = if (($cases | Where-Object { $_.status -ne 'passed' }).Count -eq 0) { 'passed' } else { 'failed' }
    cases = $cases
}
[IO.File]::WriteAllText((Join-Path $Output 'mechanics-report.json'), ($report | ConvertTo-Json -Depth 12))
Write-Output ($report | ConvertTo-Json -Depth 12)
if ($report.status -ne 'passed') { exit 1 }
