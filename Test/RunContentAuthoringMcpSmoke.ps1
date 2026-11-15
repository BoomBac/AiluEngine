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

$editorProcess = $null
$mcpProcess = $null
try {
    $arguments = @("`"$projectFile`"", '--scene', $Scene, '--automation-grant=all', '--exit-after-frames', '1800')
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

    $null = Invoke-Mcp 'initialize' @{}

    $observed = Call-Tool 'editor.observe' @{ max_entities = 128; max_logs = 4 }
    $player = @($observed.entities | Where-Object { $_.name -eq 'M4 Player' }) | Select-Object -First 1
    if (-not $player) { throw 'generated scene has no M4 Player entity' }
    $ground = @($observed.entities | Where-Object { $_.name -eq 'M4 Ground' }) | Select-Object -First 1
    if (-not $ground) { throw 'generated scene has no M4 Ground entity' }

    $previewRecipe = @{
        id = 'm4_live_preview'; version = 1
        input_actions = @(@{ name = 'Move'; type = 'axis1d' })
        entities = @(@{ id = 'marker'; name = 'Live Marker'; position = @(1.0, 2.0, 0.0) })
    }
    $preview = Call-Tool 'game.recipe.preview' @{ recipe = $previewRecipe }
    if ($preview.valid -ne $true) { throw "recipe preview conflicts: $($preview.conflicts | ConvertTo-Json -Compress -Depth 10)" }
    $marker = @($preview.entities | Where-Object { $_.id -eq 'marker' }) | Select-Object -First 1
    if (-not $marker -or $marker.action -ne 'create') { throw 'recipe preview did not map the new marker entity' }

    $materialToken = [Guid]::NewGuid().ToString('N').Substring(0, 8)
    $material = Call-Tool 'asset.create' @{
        asset_path = "project://Materials/M4Live_$materialToken.alasset"; kind = 'material'
    }
    if (-not $material.asset_guid) { throw 'asset.create returned no material guid' }
    $inspected = Call-Tool 'asset.inspect' @{ asset_guid = $material.asset_guid }
    if ($inspected.type -ne 'Ailu.Render.Material') { throw "asset.inspect returned type $($inspected.type)" }

    $start = Call-Tool 'gameplay.start' @{
        seed = 1234; fixed_delta_time = 0.0166666667; max_steps = 6000; run_id = 'm4-live'
        input_actions = @(@{ name = 'Move'; type = 'axis1d' }, @{ name = 'Jump'; type = 'button' })
    }
    if ($start.state -ne 'running') { throw "gameplay.start state=$($start.state)" }

    function Save-GameplayCapture([string]$fileName, [int]$expectedStep) {
        $capture = Call-Tool 'gameplay.capture' @{ view_kind = 'game'; width = 320; height = 180 }
        $captureId = [int]$capture.capture_id
        if ($captureId -le 0) { throw 'gameplay.capture returned no capture id' }
        $captureState = 'waiting_render'
        for ($attempt = 0; $attempt -lt 300 -and $captureState -ne 'completed'; $attempt++) {
            Start-Sleep -Milliseconds 100
            $captureStatus = Call-Tool 'render.capture_view_status' @{ capture_id = $captureId }
            $captureState = [string]$captureStatus.state
            if ($captureState -in @('failed', 'cancelled')) { throw "gameplay capture ended as $captureState" }
        }
        if ($captureState -ne 'completed') { throw "gameplay capture did not complete: $captureState" }

        $readResponse = Invoke-Mcp 'tools/call' @{
            name = 'render.capture_view_read'
            arguments = @{ capture_id = $captureId; max_bytes = 8388608 }
        }
        if ($readResponse.result.isError -ne $false) { throw "capture read failed: $($readResponse.result.content[0].text)" }
        $imageContent = @($readResponse.result.content | Where-Object { $_.type -eq 'image' })
        if ($imageContent.Count -ne 1) { throw 'MCP capture read did not return image content' }
        $imageBytes = [Convert]::FromBase64String($imageContent[0].data)
        if ($imageBytes.Length -lt 8 -or $imageBytes[0] -ne 0x89 -or $imageBytes[1] -ne 0x50) {
            throw 'generated content capture is not a PNG'
        }
        $imagePath = Join-Path $Output $fileName
        [IO.File]::WriteAllBytes($imagePath, $imageBytes)
        $metadata = ($readResponse.result.content | Where-Object { $_.type -eq 'text' } | Select-Object -First 1).text | ConvertFrom-Json
        if ($metadata.run_id -ne 'm4-live' -or [int]$metadata.gameplay_step -ne $expectedStep) {
            throw "capture metadata is not bound to run/step: run_id=$($metadata.run_id), step=$($metadata.gameplay_step)"
        }
        return @{ bytes = $imageBytes.Length; capture_id = $captureId; path = $imagePath }
    }

    $step0Capture = Save-GameplayCapture 'generated-content-capture-step0.png' 0

    $null = Call-Tool 'gameplay.input' @{
        action = 'Move'; value = @{ type = 'axis1d'; value = 1.0 }; step = 1; hold_steps = 60
    }
    $null = Call-Tool 'gameplay.step' @{ steps = 60 }

    $status = $null
    for ($attempt = 0; $attempt -lt 300; $attempt++) {
        Start-Sleep -Milliseconds 100
        $status = Call-Tool 'gameplay.status' @{}
        if ($status.state -eq 'failed') { throw 'gameplay run failed while stepping' }
        if ([int]$status.steps_completed -ge 60) { break }
    }
    if ([int]$status.steps_completed -lt 60) { throw "steps did not complete: $($status.steps_completed)" }

    $snapshot = Call-Tool 'gameplay.snapshot' @{
        max_entities = 4; entity_guids = @($player.guid); max_events = 16
    }
    $probe = @($snapshot.entities | Where-Object { $_.entity_guid -eq $player.guid }) | Select-Object -First 1
    if (-not $probe) { throw 'gameplay.snapshot did not contain M4 Player' }
    $x = [double]$probe.position[0]
    if ($x -lt 5.8 -or $x -gt 6.2) { throw "generated lua controller moved player to x=$x" }

    $assertions = @(
        @{ type = 'entity_exists'; entity_guid = $player.guid },
        @{ type = 'position_near'; entity_guid = $player.guid; position = @(6.0, 0.0, 0.0); tolerance = 0.25 },
        @{ type = 'value_within'; field = 'steps_completed'; value = 60; tolerance = 0 }
    )
    $assert = Call-Tool 'gameplay.assert' @{ assertions = $assertions }
    if ($assert.passed -ne $true) { throw "gameplay.assert failed: $($assert.failures | ConvertTo-Json -Compress)" }

    $step60Capture = Save-GameplayCapture 'generated-content-capture.png' 60

    $stop = Call-Tool 'gameplay.stop' @{ cancel = $false }
    if ($stop.state -ne 'completed' -or $stop.active -ne $false -or $stop.play_mode -ne $false) {
        throw "gameplay.stop did not restore state: $($stop | ConvertTo-Json -Compress)"
    }

    $mcpProcess.StandardInput.Close()
    $mcpProcess.WaitForExit(15000) | Out-Null
    Write-Output 'M4 ContentAuthoringMcpSmoke: PASS'
    Write-Output "preview=ok material=$($material.asset_guid) x=$x hash=$($snapshot.state_hash) step0=$($step0Capture.bytes)B step60=$($step60Capture.bytes)B"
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
