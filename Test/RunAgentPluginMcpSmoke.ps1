param(
    [Parameter(Mandatory = $true)][string]$Editor,
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$Scene,
    [Parameter(Mandatory = $true)][string]$McpDll,
    [Parameter(Mandatory = $true)][string]$Plugin,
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
$pluginDll = (Resolve-Path -LiteralPath $Plugin).Path
New-Item -ItemType Directory -Force -Path $Output | Out-Null
$sessionPath = Join-Path $projectPath '.ailu/editor_session.json'
Remove-Item -LiteralPath $sessionPath -ErrorAction SilentlyContinue

$editorProcess = $null
$mcpProcess = $null
try {
    $arguments = @("`"$projectFile`"", '--scene', $Scene, '--automation-grant=all', '--plugin', "`"$pluginDll`"",
        '--exit-after-frames', '7200')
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
    function Capture-Window([string]$label) {
        $directory = Join-Path $Output $label
        New-Item -ItemType Directory -Force -Path $directory | Out-Null
        $null = Call-Tool 'render.capture_window' @{ output_directory = $directory }
        $state = 'waiting'
        for ($attempt = 0; $attempt -lt 300; $attempt++) {
            Start-Sleep -Milliseconds 150
            $status = Call-Tool 'render.capture_status' @{}
            $state = [string]$status.state
            if ($state -eq 'completed') {
                $file = Get-ChildItem -LiteralPath $directory -Filter *.png -Recurse | Select-Object -First 1
                if (-not $file) { throw "window capture '$label' produced no PNG" }
                return $file.FullName
            }
            if ($state -in @('failed', 'cancelled')) { throw "window capture '$label' ended as $state" }
        }
        throw "window capture '$label' did not complete: $state"
    }

    $null = Invoke-Mcp 'initialize' @{}

    $observed = Call-Tool 'editor.observe' @{ max_entities = 128; max_logs = 4 }
    $player = @($observed.entities | Where-Object { $_.name -eq 'M4 Player' }) | Select-Object -First 1
    $ground = @($observed.entities | Where-Object { $_.name -eq 'M4 Ground' }) | Select-Object -First 1
    if (-not $player -or -not $ground) { throw 'generated scene does not contain M4 Player/M4 Ground' }

    # Real screenshot artifact referenced by the agent plan.
    $view = Call-Tool 'render.capture_view' @{ view_kind = 'game'; width = 320; height = 180; run_id = 'm5-live' }
    $viewId = [int]$view.capture_id
    $viewState = 'waiting_render'
    for ($attempt = 0; $attempt -lt 300 -and $viewState -ne 'completed'; $attempt++) {
        Start-Sleep -Milliseconds 100
        $status = Call-Tool 'render.capture_view_status' @{ capture_id = $viewId }
        $viewState = [string]$status.state
        if ($viewState -in @('failed', 'cancelled')) { throw "view capture ended as $viewState" }
    }
    if ($viewState -ne 'completed') { throw "view capture did not complete: $viewState" }
    $status = Call-Tool 'render.capture_view_status' @{ capture_id = $viewId }
    $capturePath = @($status.files)[0]
    if (-not $capturePath) { throw 'view capture returned no files' }

    $begin = Call-Tool 'agent.session.begin' @{ request = 'Inspect and rename the generated player'; agent = 'external-mcp' }
    $sessionId = [string]$begin.session_id
    if (-not $sessionId) { throw 'agent.session.begin returned no session_id' }

    $renameStep = @{
        operation = 'scene.rename_entity'
        summary = 'Rename M4 Player to M5 Agent Player'
        arguments = @{ entity_guid = $player.guid; new_name = 'M5 Agent Player' }
        artifacts = @(@{ kind = 'capture'; capture_id = $viewId; run_id = 'm5-live'; path = $capturePath })
    }
    $deleteStep = @{
        operation = 'scene.delete_entity'
        summary = 'Delete M4 Ground (requires destructive approval)'
        arguments = @{ entity_guid = $ground.guid }
    }
    $plan = Call-Tool 'agent.session.plan' @{ session_id = $sessionId; steps = @($renameStep, $deleteStep) }
    if ($plan.state -ne 'needs_approval') { throw "agent plan state=$($plan.state)" }

    $state = Call-Tool 'agent.session.state' @{ session_id = $sessionId }
    $session = @($state.sessions) | Select-Object -First 1
    if (-not $session -or @($session.steps).Count -ne 2) { throw 'agent state did not return two plan steps' }
    if (-not @($session.steps)[0].artifacts) { throw 'agent state did not preserve the capture artifact' }

    $null = Call-Tool 'editor.activate_panel' @{ type_name = 'Ailu::Editor::AgentDockWindow' }
    Start-Sleep -Milliseconds 500

    $initialTheme = Call-Tool 'editor.theme' @{}
    $originalPreset = [string]$initialTheme.preset
    try {
        $null = Call-Tool 'editor.theme' @{ preset = 'Dark' }
        Start-Sleep -Milliseconds 500
        $darkPath = Capture-Window 'agent-dock-dark'
        $null = Call-Tool 'editor.theme' @{ preset = 'Light' }
        Start-Sleep -Milliseconds 500
        $lightPath = Capture-Window 'agent-dock-light'
    }
    finally {
        if ($originalPreset) { $null = Call-Tool 'editor.theme' @{ preset = $originalPreset } }
    }

    $observedAfter = Call-Tool 'editor.observe' @{ max_entities = 128; max_logs = 4 }
    $playerAfter = @($observedAfter.entities | Where-Object { $_.guid -eq $player.guid }) | Select-Object -First 1
    $groundAfter = @($observedAfter.entities | Where-Object { $_.guid -eq $ground.guid }) | Select-Object -First 1
    if (-not $playerAfter -or $playerAfter.name -ne 'M4 Player' -or -not $groundAfter) {
        throw 'agent plan changed the scene before user approval'
    }

    $cancelled = Call-Tool 'agent.session.cancel' @{ session_id = $sessionId; reason = 'live smoke cleanup' }
    if ($cancelled.state -ne 'cancelled') { throw "agent.session.cancel state=$($cancelled.state)" }

    $unloaded = Call-Tool 'plugin.unload' @{ plugin_id = 'com.ailu.agent' }
    if ($unloaded.loaded -ne $false) { throw 'agent plugin was not unloaded' }
    Start-Sleep -Milliseconds 800
    $activateAfterUnload = Invoke-Mcp 'tools/call' @{
        name = 'editor.activate_panel'
        arguments = @{ type_name = 'Ailu::Editor::AgentDockWindow' }
    }
    if ($activateAfterUnload.result.isError -ne $true) {
        throw 'Agent dock remained available after plugin unload'
    }
    $listed = Call-Tool 'plugin.list' @{}
    $agentEntry = @($listed.plugins | Where-Object { $_.id -eq 'com.ailu.agent' }) | Select-Object -First 1
    if ($agentEntry -and $agentEntry.loaded -ne $false) { throw 'plugin.list still reports the agent plugin loaded' }

    $loaded = Call-Tool 'plugin.load' @{ plugin_id = 'com.ailu.agent' }
    if ($loaded.loaded -ne $true) { throw 'agent plugin did not reload' }
    Start-Sleep -Milliseconds 800
    $null = Call-Tool 'editor.activate_panel' @{ type_name = 'Ailu::Editor::AgentDockWindow' }
    $reloadedState = Call-Tool 'agent.session.state' @{}
    if (@($reloadedState.sessions).Count -ne 0) { throw 'reloaded agent plugin retained sessions' }

    $mcpProcess.StandardInput.Close()
    $mcpProcess.WaitForExit(15000) | Out-Null
    Write-Output 'M5 AgentPluginMcpSmoke: PASS'
    Write-Output "session=$sessionId state=needs_approval capture=$viewId steps=2 dark=$darkPath light=$lightPath"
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
