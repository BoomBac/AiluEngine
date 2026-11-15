param(
    [Parameter(Mandatory = $true)][string]$Editor,
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$Scene,
    [Parameter(Mandatory = $true)][string]$McpDll,
    [Parameter(Mandatory = $true)][string]$Fixture,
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
$fixture = (Resolve-Path -LiteralPath $Fixture).Path
New-Item -ItemType Directory -Force -Path $Output | Out-Null
$sessionPath = Join-Path $projectPath '.ailu/editor_session.json'
Remove-Item -LiteralPath $sessionPath -ErrorAction SilentlyContinue

$promptPath = Join-Path $fixture 'prompt.md'
$recipePath = Join-Path $fixture 'game.recipe.json'
$replayPath = Join-Path $fixture 'replay.json'
$acceptancePath = Join-Path $fixture 'acceptance.json'
$projectAssetsPath = Join-Path $fixture 'project_assets.json'
$defectPath = Join-Path $fixture 'defect.json'
$luaPath = Join-Path $fixture 'scripts/player_controller.lua'
Copy-Item -LiteralPath $promptPath -Destination (Join-Path $Output 'prompt.md') -Force
Copy-Item -LiteralPath $recipePath -Destination (Join-Path $Output 'game.recipe.json') -Force
Copy-Item -LiteralPath $replayPath -Destination (Join-Path $Output 'replay.json') -Force
Copy-Item -LiteralPath $acceptancePath -Destination (Join-Path $Output 'acceptance.json') -Force
Copy-Item -LiteralPath $projectAssetsPath -Destination (Join-Path $Output 'project_assets.json') -Force
Copy-Item -LiteralPath $defectPath -Destination (Join-Path $Output 'defect.json') -Force
Copy-Item -LiteralPath $luaPath -Destination (Join-Path $Output 'player_controller.lua') -Force

function Get-FileHashHex([string]$path) {
    $text = [IO.File]::ReadAllText($path).Replace("`r", "")
    $bytes = [Text.Encoding]::UTF8.GetBytes($text)
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        return ([BitConverter]::ToString($sha.ComputeHash($bytes))).Replace('-', '').ToLowerInvariant()
    }
    finally {
        $sha.Dispose()
    }
}

$fixtureHashes = @{
    prompt        = Get-FileHashHex $promptPath
    recipe        = Get-FileHashHex $recipePath
    replay        = Get-FileHashHex $replayPath
    acceptance    = Get-FileHashHex $acceptancePath
    defect        = Get-FileHashHex $defectPath
    project_assets = Get-FileHashHex $projectAssetsPath
    script        = Get-FileHashHex $luaPath
}
# Immutable M6 baseline (SHA-256). Keep in sync with the FNV lock in
# Editor/Src/Automation/E2EGameAcceptance.cpp when the fixture is intentionally changed.
$expectedFixtureHashes = @{
    prompt        = '672a3fe32535853bca1283fb7ca82c71cc0eeb964d258afeac26857f974f25d0'
    recipe        = '6820dce4c8776635b91809582c8bfe417b9837cf1538a75390a5bd951c1c0bd0'
    replay        = '74b199d05bac2d8384f99716d5f40fa3241db7d0bc97e015523526f2bd75c07f'
    acceptance    = '87bf2c09698fa5174837ddad4509aa21759fbcabc4c32bd25d86e59a04bdf884'
    defect        = '0ee90647aece3a9ed2d036265fc7d12ec14f55e742a543d428f20739e68057eb'
    project_assets = 'cd85593a707fb9d1af41ae457380d5794a68735ba9b1896e40a9f341a2f5c360'
    script        = 'decca204486d8f9a9b2aaba5bd1e4d4b7c8c0915265da85da6c3d388f2bbd138'
}
foreach ($key in @('prompt', 'recipe', 'replay', 'acceptance', 'defect', 'project_assets', 'script')) {
    if ($fixtureHashes[$key] -ne $expectedFixtureHashes[$key]) {
        throw "M6 fixture '$key' does not match the locked baseline; change the acceptance fixture explicitly"
    }
}

$recipe = Get-Content -LiteralPath $recipePath -Raw | ConvertFrom-Json
foreach ($scriptEntry in @($recipe.scripts)) {
    if ($scriptEntry.source -is [string] -and $scriptEntry.source.StartsWith('@fixture:')) {
        $relative = $scriptEntry.source.Substring('@fixture:'.Length)
        $scriptEntry.source = [IO.File]::ReadAllText((Join-Path $fixture $relative))
    }
}
[IO.File]::WriteAllText((Join-Path $Output 'game.recipe.resolved.json'), ($recipe | ConvertTo-Json -Depth 40))
$replay = Get-Content -LiteralPath $replayPath -Raw | ConvertFrom-Json
$acceptance = Get-Content -LiteralPath $acceptancePath -Raw | ConvertFrom-Json
$defect = Get-Content -LiteralPath $defectPath -Raw | ConvertFrom-Json

$tracked = $acceptance.tracked
$playerName = [string]$tracked.player
$enemyName = [string]$tracked.enemy
$scoreBarName = [string]$tracked.score_bar
$projectileName = [string]$tracked.projectile
$shotEvent = [string]$tracked.events.shot
$killEvent = [string]$tracked.events.kill
$scoreEvent = [string]$tracked.events.score
$gameOverEvent = [string]$tracked.events.game_over

$editorProcess = $null
$mcpProcess = $null
$nextId = 1
$captures = New-Object System.Collections.ArrayList
$stepStats = New-Object System.Collections.ArrayList

function Invoke-Mcp([string]$method, $params) {
    $request = @{ jsonrpc = '2.0'; id = $script:nextId++; method = $method; params = $params }
    $mcpProcess.StandardInput.WriteLine(($request | ConvertTo-Json -Compress -Depth 50))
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

function Get-Metrics($snapshot) {
    $player = @($snapshot.entities | Where-Object { $_.name -eq $playerName }) | Select-Object -First 1
    $bar = @($snapshot.entities | Where-Object { $_.name -eq $scoreBarName }) | Select-Object -First 1
    $shots = @($snapshot.events | Where-Object { $_.type -eq $shotEvent }).Count
    $kills = @($snapshot.events | Where-Object { $_.type -eq $killEvent }).Count
    $scores = @($snapshot.events | Where-Object { $_.type -eq $scoreEvent }).Count
    $gameOvers = @($snapshot.events | Where-Object { $_.type -eq $gameOverEvent }).Count
    $projectiles = @($snapshot.entities | Where-Object { $_.name -eq $projectileName }).Count
    $x = if ($player) { [double]$player.position[0] } else { 0.0 }
    $barScale = if ($bar) { [double]$bar.scale[0] } else { 0.0 }
    return [pscustomobject]@{
        step        = [int]$snapshot.status.steps_completed
        player_x    = $x
        bar_scale   = $barScale
        shots       = $shots
        kills       = $kills
        score       = $scores
        game_over   = $gameOvers
        projectiles = $projectiles
        state_hash  = [string]$snapshot.state_hash
    }
}

function Assert-Metrics($metrics, $expect, [string]$label, [bool]$expectPass) {
    $failures = New-Object System.Collections.ArrayList
    if ($null -ne $expect.player_x) {
        if ([Math]::Abs($metrics.player_x - [double]$expect.player_x) -gt [double]$expect.player_tolerance) {
            [void]$failures.Add("$label player_x=$($metrics.player_x) expected=$($expect.player_x)")
        }
    }
    if ($null -ne $expect.shots -and $metrics.shots -ne [int]$expect.shots) {
        [void]$failures.Add("$label shots=$($metrics.shots) expected=$($expect.shots)")
    }
    if ($null -ne $expect.kills -and $metrics.kills -ne [int]$expect.kills) {
        [void]$failures.Add("$label kills=$($metrics.kills) expected=$($expect.kills)")
    }
    if ($null -ne $expect.score -and $metrics.score -ne [int]$expect.score) {
        [void]$failures.Add("$label score=$($metrics.score) expected=$($expect.score)")
    }
    if ($null -ne $expect.bar_scale) {
        if ([Math]::Abs($metrics.bar_scale - [double]$expect.bar_scale) -gt [double]$expect.bar_tolerance) {
            [void]$failures.Add("$label bar_scale=$($metrics.bar_scale) expected=$($expect.bar_scale)")
        }
    }
    if ($null -ne $expect.game_over) {
        $observed = $metrics.game_over -gt 0
        if ($observed -ne [bool]$expect.game_over) {
            [void]$failures.Add("$label game_over=$observed expected=$($expect.game_over)")
        }
    }
    if ($null -ne $expect.projectiles -and $metrics.projectiles -ne [int]$expect.projectiles) {
        [void]$failures.Add("$label projectiles=$($metrics.projectiles) expected=$($expect.projectiles)")
    }
    if ($expectPass -and $failures.Count -gt 0) {
        throw "M6 MCP acceptance failed: $($failures -join '; ')"
    }
    return $failures
}

function Save-GameplayCapture([string]$label, [int]$expectedStep) {
    $pre = Call-Tool 'gameplay.status' @{}
    if ($pre.active -ne $true) {
        throw "gameplay.capture '$label' requested with inactive run: state=$($pre.state) step=$($pre.steps_completed) error=$($pre.error_message)"
    }
    $capture = Call-Tool 'gameplay.capture' @{ view_kind = 'game'; width = 480; height = 270 }
    $captureId = [int]$capture.capture_id
    if ($captureId -le 0) { throw "gameplay.capture '$label' returned no capture id" }
    $captureState = [string]$capture.state
    for ($attempt = 0; $attempt -lt 600 -and $captureState -ne 'completed'; $attempt++) {
        Start-Sleep -Milliseconds 100
        $status = Call-Tool 'render.capture_view_status' @{ capture_id = $captureId }
        $captureState = [string]$status.state
        if ($captureState -in @('failed', 'cancelled')) {
            throw "gameplay capture '$label' ended as $captureState"
        }
    }
    if ($captureState -ne 'completed') { throw "gameplay capture '$label' did not complete" }

    $read = Invoke-Mcp 'tools/call' @{
        name = 'render.capture_view_read'
        arguments = @{ capture_id = $captureId; max_bytes = 8388608 }
    }
    if ($read.result.isError -ne $false) { throw "capture read failed: $($read.result.content[0].text)" }
    $imageContent = @($read.result.content | Where-Object { $_.type -eq 'image' })
    if ($imageContent.Count -ne 1) { throw "capture '$label' did not return image content" }
    $bytes = [Convert]::FromBase64String($imageContent[0].data)
    if ($bytes.Length -lt 8 -or $bytes[0] -ne 0x89 -or $bytes[1] -ne 0x50) {
        throw "capture '$label' is not a PNG"
    }
    $metadata = ($read.result.content | Where-Object { $_.type -eq 'text' } | Select-Object -First 1).text | ConvertFrom-Json
    if ([int]$metadata.gameplay_step -ne $expectedStep) {
        throw "capture '$label' step=$($metadata.gameplay_step) expected=$expectedStep"
    }
    $path = Join-Path $Output "$label.png"
    [IO.File]::WriteAllBytes($path, $bytes)
    [void]$captures.Add([pscustomobject]@{
        label = $label; run_id = [string]$metadata.run_id; step = $expectedStep; path = $path; bytes = $bytes.Length
    })
    return $path
}

function Start-GameplayRun([string]$runId) {
    $arguments = @{
        seed = [int]$replay.seed
        fixed_delta_time = [double]$replay.fixed_delta_time
        max_steps = [int]$replay.max_steps
        run_id = $runId
        input_actions = @($replay.input_actions)
    }
    $start = Call-Tool 'gameplay.start' $arguments
    if ($start.state -ne 'running') { throw "gameplay.start state=$($start.state)" }
    foreach ($action in @($replay.actions)) {
        [void](Call-Tool 'gameplay.input' @{
            action = [string]$action.action
            value = $action.value
            step = [int]$action.step
            hold_steps = [int]$action.hold_steps
        })
    }
}

function Step-To([int]$targetStep) {
    $status = Call-Tool 'gameplay.status' @{}
    $current = [int]$status.steps_completed
    if ($current -lt $targetStep) {
        [void](Call-Tool 'gameplay.step' @{ steps = ($targetStep - $current) })
    }
    for ($attempt = 0; $attempt -lt 1200; $attempt++) {
        Start-Sleep -Milliseconds 50
        $status = Call-Tool 'gameplay.status' @{}
        if ($status.state -eq 'failed') { throw "gameplay run failed: $($status.error_message)" }
        if ([int]$status.steps_completed -ge $targetStep) { break }
    }
    if ([int]$status.steps_completed -lt $targetStep) {
        throw "gameplay steps did not reach $targetStep (current $($status.steps_completed))"
    }
}

function Invoke-Replay([string]$runId, [bool]$expectPass, [string]$capturePrefix) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    Start-GameplayRun $runId
    $results = New-Object System.Collections.ArrayList
    foreach ($checkpoint in @($acceptance.checkpoints)) {
        Step-To ([int]$checkpoint.step)
        $snapshot = Call-Tool 'gameplay.snapshot' @{ max_entities = 128; max_events = 128 }
        $metrics = Get-Metrics $snapshot
        Write-Output "checkpoint step=$($checkpoint.step) x=$($metrics.player_x) shots=$($metrics.shots) kills=$($metrics.kills) score=$($metrics.score)"
        $failures = Assert-Metrics $metrics $checkpoint ("step " + $checkpoint.step) $expectPass
        [void]$results.Add([pscustomobject]@{ step = [int]$checkpoint.step; metrics = $metrics; failures = @($failures) })
        if ($checkpoint.capture) {
            [void](Save-GameplayCapture "$capturePrefix-$($checkpoint.capture)" ([int]$checkpoint.step))
        }
    }
    $finalSnapshot = Call-Tool 'gameplay.snapshot' @{ max_entities = 128; max_events = 128 }
    $finalMetrics = Get-Metrics $finalSnapshot
    $finalFailures = Assert-Metrics $finalMetrics $acceptance.final 'final' $expectPass
    $assertions = @(
        @{ type = 'value_within'; field = 'steps_completed'; value = [int]$acceptance.final.step; tolerance = 0 },
        @{ type = 'event_occurred'; event_type = $shotEvent },
        @{ type = 'event_occurred'; event_type = $killEvent },
        @{ type = 'event_occurred'; event_type = $scoreEvent }
    )
    if ([bool]$acceptance.final.game_over) {
        $assertions += @{ type = 'event_occurred'; event_type = $gameOverEvent }
    }
    $assertions += @{ type = 'scene_error_count'; max = [int]$acceptance.final.max_log_errors }
    $native = Call-Tool 'gameplay.assert' @{ assertions = $assertions }
    if ($expectPass -and $native.passed -ne $true) {
        throw "gameplay.assert failed: $($native.failures | ConvertTo-Json -Compress -Depth 10)"
    }
    $stop = Call-Tool 'gameplay.stop' @{ cancel = $false }
    if ($stop.active -ne $false -or $stop.play_mode -ne $false) {
        throw "gameplay.stop did not restore state: $($stop | ConvertTo-Json -Compress)"
    }
    $watch.Stop()
    [void]$stepStats.Add([pscustomobject]@{ run_id = $runId; duration_ms = $watch.ElapsedMilliseconds; steps = [int]$acceptance.final.step })
    return [pscustomobject]@{
        metrics = $finalMetrics
        checkpoint_results = @($results)
        final_failures = @($finalFailures)
        native = $native
        duration_ms = $watch.ElapsedMilliseconds
    }
}

function Set-EnemyPreset([string]$preset) {
    $target = @{ kind = 'component'; entity_guid = $script:enemyGuid; component_type = 'Ailu.ECS.Collider2DComponent' }
    $operation = @{
        operation = 'scene.set_property'
        arguments = @{ target = $target; property_path = '_preset'; value = $preset }
    }
    [void](Call-Tool 'editor.apply_transaction' @{ operations = @($operation) })
    $inspect = Call-Tool 'scene.inspect_entity' @{
        entity_guid = $script:enemyGuid
        components = @(@{ type = 'Ailu.ECS.Collider2DComponent'; property_paths = @('_preset') })
    }
    $component = @($inspect.components | Where-Object { $_.type -eq 'Ailu.ECS.Collider2DComponent' }) | Select-Object -First 1
    if (-not $component -or $component.properties._preset -ne $preset) {
        throw "collider preset was not set to $preset"
    }
}

try {
    $arguments = @("`"$projectFile`"", '--scene', $Scene, '--automation-grant=all', '--exit-after-frames', '9000')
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
    $toolList = Invoke-Mcp 'tools/list' @{}
    $toolNames = @($toolList.result.tools | ForEach-Object { $_.name })
    $agentTools = @($toolNames | Where-Object { $_ -like 'agent.session.*' })
    if ($agentTools.Count -ne 0) { throw "agent plugin tools were present without the plugin: $($agentTools -join ',')" }
    $methods = Call-Tool 'automation.list_methods' @{}
    $agentMethods = @($methods.methods | Where-Object { $_.name -like 'agent.session.*' })
    if ($agentMethods.Count -ne 0) { throw 'agent.session.* methods were registered without the plugin' }

    $observed = Call-Tool 'editor.observe' @{ max_entities = 128; max_logs = 4 }
    if (@($observed.entities | Where-Object { $_.name -eq $playerName }).Count -ne 0) {
        throw 'MCP baseline scene is not empty'
    }

    # Fixture art/input assets are initial project content. Copy the CC0 PNGs
    # into the project, then import them through the public asset.create path.
    $projectAssets = Get-Content -LiteralPath $projectAssetsPath -Raw | ConvertFrom-Json
    foreach ($entry in @($projectAssets.assets)) {
        if ($entry.kind -eq 'texture') {
            $sourceName = Split-Path -Leaf ([string]$entry.source_path)
            $sourceFile = Join-Path $Fixture "textures/$sourceName"
            $relative = ([string]$entry.source_path).Substring('project://'.Length)
            $targetFile = Join-Path $projectPath ("Assets/" + $relative)
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $targetFile) | Out-Null
            if (-not (Test-Path -LiteralPath $targetFile)) {
                Copy-Item -LiteralPath $sourceFile -Destination $targetFile
            }
        }
        $created = Call-Tool 'asset.create' $entry
        if (-not $created.asset_guid) {
            throw "project asset creation failed for $($entry.asset_path)"
        }
    }

    $preview = Call-Tool 'game.recipe.preview' @{ recipe = $recipe }
    if ($preview.valid -ne $true) { throw "recipe preview conflicts: $($preview.conflicts | ConvertTo-Json -Compress -Depth 10)" }
    $applied = Call-Tool 'game.recipe.apply' @{ recipe = $recipe }
    $player = @($applied.entities | Where-Object { $_.id -eq $tracked.entity_ids.player }) | Select-Object -First 1
    $enemy = @($applied.entities | Where-Object { $_.id -eq $tracked.entity_ids.enemy }) | Select-Object -First 1
    if (-not $player -or -not $enemy) { throw 'recipe apply did not create player/enemy entities' }
    $script:enemyGuid = [string]$enemy.entity_guid
    $script:playerGuid = [string]$player.entity_guid
    [void](Call-Tool 'scene.save' @{})

    $mainRun = Invoke-Replay 'm6-mcp-acceptance' $true 'acceptance'
    if ($mainRun.metrics.score -ne [int]$acceptance.final.score) {
        throw "main run score=$($mainRun.metrics.score) expected=$($acceptance.final.score)"
    }

    # Inject the content defect: the enemy no longer blocks projectile contacts.
    Set-EnemyPreset ([string]$defect.bad_value)
    $defectRun = Invoke-Replay 'm6-mcp-defect' $false 'defect'
    $defectExpected = $acceptance.defect
    [void](Assert-Metrics $defectRun.metrics $defectExpected 'defect' $true)
    if ($defectRun.native.passed -ne $false) {
        throw 'native assertions unexpectedly passed with the defect active'
    }

    # Repair the controlled scene data and replay again.
    Set-EnemyPreset ([string]$defect.good_value)
    $repairRun = Invoke-Replay 'm6-mcp-repair' $true 'repair'
    [void](Call-Tool 'scene.save' @{})

    $finalHashes = @{
        prompt        = Get-FileHashHex $promptPath
        recipe        = Get-FileHashHex $recipePath
        replay        = Get-FileHashHex $replayPath
        acceptance    = Get-FileHashHex $acceptancePath
        defect        = Get-FileHashHex $defectPath
        project_assets = Get-FileHashHex $projectAssetsPath
        script        = Get-FileHashHex $luaPath
    }
    foreach ($key in @('prompt', 'recipe', 'replay', 'acceptance', 'defect', 'project_assets', 'script')) {
        if ($finalHashes[$key] -ne $fixtureHashes[$key]) { throw "fixture file '$key' changed during the run" }
    }

    $report = [pscustomobject]@{
        schema_version = 1
        status = 'passed'
        route = 'external-mcp-no-plugin'
        fixture = [pscustomobject]@{ directory = $fixture; hashes = $fixtureHashes }
        tracked = $tracked
        build = $applied
        acceptance = [pscustomobject]@{
            final_metrics = $mainRun.metrics
            checkpoints = $mainRun.checkpoint_results
            native = $mainRun.native
            duration_ms = $mainRun.duration_ms
        }
        defect = [pscustomobject]@{
            preset_injected = [string]$defect.bad_value
            preset_repaired = [string]$defect.good_value
            metrics = $defectRun.metrics
            native = $defectRun.native
            checkpoints = $defectRun.checkpoint_results
            diagnosis = "enemy collider preset $($defect.bad_value) prevented projectile contact; kills=$($defectRun.metrics.kills), score=$($defectRun.metrics.score)"
        }
        repair = [pscustomobject]@{
            final_metrics = $repairRun.metrics
            checkpoints = $repairRun.checkpoint_results
            native = $repairRun.native
            duration_ms = $repairRun.duration_ms
        }
        captures = @($captures)
        step_stats = @($stepStats)
        plugin_tools_absent = $true
    }
    [IO.File]::WriteAllText((Join-Path $Output 'mcp-report.json'), ($report | ConvertTo-Json -Depth 40))

    $mcpProcess.StandardInput.Close()
    $mcpProcess.WaitForExit(15000) | Out-Null
    Write-Output 'M6 E2EGameMcpSmoke: PASS'
    Write-Output "player=$($mainRun.metrics.player_x) kills=$($mainRun.metrics.kills) score=$($mainRun.metrics.score) defect_kills=$($defectRun.metrics.kills) captures=$($captures.Count)"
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
