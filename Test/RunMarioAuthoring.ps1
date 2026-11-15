param(
    [Parameter(Mandatory = $true)][string]$Editor,
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$McpDll,
    [Parameter(Mandatory = $true)][string]$Fixture,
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
$fixture = (Resolve-Path -LiteralPath $Fixture).Path
New-Item -ItemType Directory -Force -Path $Output | Out-Null

$sceneUri = 'project://Scenes/Mario11.almap'
$sceneFile = Join-Path $projectPath 'Assets/Scenes/Mario11.almap'
if (-not (Test-Path -LiteralPath $sceneFile)) {
    $template = Join-Path $projectPath 'Assets/Scenes/EmptyEditor.almap'
    if (-not (Test-Path -LiteralPath $template)) { throw "missing scene template: $template" }
    $text = [IO.File]::ReadAllText($template)
    $guid = [guid]::NewGuid().ToString()
    $text = $text -replace '"_guid": "[0-9a-fA-F-]{36}"', "`"_guid`": `"$guid`""
    $text = $text -replace '"_asset_name": "EmptyEditor"', '"_asset_name": "Mario11"'
    [IO.File]::WriteAllText($sceneFile, $text, (New-Object System.Text.UTF8Encoding($false)))
    Write-Output "created scene $sceneFile"
}
$sceneUri = 'project://Scenes/Mario11.almap'

$recipePath = Join-Path $fixture 'recipe.json'
$recipe = Get-Content -LiteralPath $recipePath -Raw | ConvertFrom-Json
foreach ($scriptEntry in @($recipe.scripts)) {
    if ($scriptEntry.source -is [string] -and $scriptEntry.source.StartsWith('@fixture:')) {
        $relative = $scriptEntry.source.Substring('@fixture:'.Length)
        $scriptEntry.source = [IO.File]::ReadAllText((Join-Path $fixture $relative))
    }
}
[IO.File]::WriteAllText((Join-Path $Output 'recipe.resolved.json'), ($recipe | ConvertTo-Json -Depth 60))

# Copy the texture sources referenced by the recipe into the project. The
# fixture textures folder is flat; the asset stem is the texture asset name.
$textureDir = Join-Path $projectPath 'Assets/Textures/Mario'
New-Item -ItemType Directory -Force -Path $textureDir | Out-Null
$textureStems = New-Object System.Collections.Generic.List[string]
foreach ($assetRef in @($recipe.asset_refs)) {
    $path = [string]$assetRef.path
    if (-not $path.StartsWith('project://Textures/Mario/')) { continue }
    $assetName = [IO.Path]::GetFileNameWithoutExtension($path)
    $textureStems.Add($assetName)
    $source = Join-Path $fixture "textures/$assetName.png"
    if (-not (Test-Path -LiteralPath $source)) { throw "fixture texture missing: $source" }
    $target = Join-Path $textureDir "$assetName.png"
    if (-not (Test-Path -LiteralPath $target)) {
        Copy-Item -LiteralPath $source -Destination $target
    }
}
Write-Output "textures referenced: $($textureStems.Count)"

$sessionPath = Join-Path $projectPath '.ailu/editor_session.json'
Remove-Item -LiteralPath $sessionPath -ErrorAction SilentlyContinue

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
function Call-Tool-AllowExists([string]$name, $arguments) {
    try { return (Call-Tool $name $arguments) }
    catch {
        if ($_.Exception.Message -match 'already exists|asset_exists') { return $null }
        throw
    }
}

try {
    $arguments = @("`"$projectFile`"", '--scene', $sceneUri, '--automation-grant=all', '--exit-after-frames', '60000')
    $editorProcess = Start-Process -FilePath $Editor -ArgumentList $arguments -PassThru `
        -RedirectStandardOutput (Join-Path $Output 'editor.log') -RedirectStandardError (Join-Path $Output 'editor.err.log')
    $deadline = [DateTime]::UtcNow.AddSeconds(120)
    while (-not (Test-Path -LiteralPath $sessionPath)) {
        if ([DateTime]::UtcNow -gt $deadline) { throw 'Editor session file was not created.' }
        if ($editorProcess.HasExited) { throw "Editor exited before creating a session (code $($editorProcess.ExitCode))." }
        Start-Sleep -Milliseconds 250
    }
    Start-Sleep -Milliseconds 1500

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
    Start-Sleep -Seconds 2

    $imported = 0
    $skipped = 0
    foreach ($stem in $textureStems) {
        $created = Call-Tool-AllowExists 'asset.create' @{
            asset_path = "project://Textures/Mario/$stem.alasset"
            kind = 'texture'
            source_path = "project://Textures/Mario/$stem.png"
        }
        if ($created -eq $null) { $skipped++ } else { $imported++ }
    }
    Write-Output "textures imported=$imported skipped=$skipped"

    $inputCreated = Call-Tool-AllowExists 'asset.create' @{
        asset_path = 'project://Input/MarioInputActions.alasset'
        kind = 'input_action'
        action_maps = @(
            @{
                name = 'MarioGameplay'
                actions = @(
                    @{ name = 'MarioMoveX'; type = 'axis1d'; positive = '<Keyboard>/d'; negative = '<Keyboard>/a' },
                    @{ name = 'MarioJump'; type = 'button'; bindings = @('<Keyboard>/space', '<Keyboard>/w', '<Keyboard>/up') },
                    @{ name = 'MarioRun'; type = 'button'; bindings = @('<Keyboard>/left_shift') }
                )
            }
        )
        contexts = @(
            @{ name = 'MarioGameplay'; priority = 0; consume_input = $false; action_maps = @('MarioGameplay') }
        )
    }
    Write-Output ("input asset: " + $(if ($inputCreated -eq $null) { 'exists' } else { 'created' }))

    # The recipe owns its script sources. A changed fixture script is a script_content_conflict
    # rather than a silent overwrite, so refresh those explicitly and re-validate.
    $scriptRefreshed = $false
    $preview = Call-Tool 'game.recipe.preview' @{ recipe = $recipe }
    if ($preview.valid -ne $true) {
        $conflicts = @($preview.conflicts)
        $scriptConflicts = @($conflicts | Where-Object { $_.code -eq 'script_content_conflict' })
        $otherConflicts = @($conflicts | Where-Object { $_.code -ne 'script_content_conflict' })
        if ($otherConflicts.Count -ne 0 -or $scriptConflicts.Count -eq 0) {
            throw "recipe preview invalid: $($conflicts | ConvertTo-Json -Depth 10)"
        }
        foreach ($scriptEntry in @($recipe.scripts)) {
            $source = [string]$scriptEntry.source
            if ($source.Length -eq 0) { continue }
            $null = Call-Tool 'asset.write_script' @{
                asset_path = [string]$scriptEntry.path
                source = $source
            }
            $scriptRefreshed = $true
        }
        $preview = Call-Tool 'game.recipe.preview' @{ recipe = $recipe }
        if ($preview.valid -ne $true) {
            throw "recipe preview invalid after script refresh: $($preview.conflicts | ConvertTo-Json -Depth 10)"
        }
    }
    $applied = Call-Tool 'game.recipe.apply' @{ recipe = $recipe }
    Write-Output "recipe apply result: $($applied | ConvertTo-Json -Compress -Depth 8)"
    [void](Call-Tool 'scene.save' @{})

    # editor.observe returns at most 128 entities, while this level has >180.
    # Validate the saved scene file directly so the check is not truncated.
    $sceneJson = Get-Content -LiteralPath $sceneFile -Raw | ConvertFrom-Json
    $sceneEntities = @($sceneJson._entities)
    $names = @($sceneEntities | ForEach-Object { $_._tag_component._name })
    $required = @('Mario', 'Mario Main Camera', 'Goomba0', 'CoinBox0', 'Brick0', 'Pipe0', 'Flag', 'HudLabels')
    $missing = @($required | Where-Object { $names -notcontains $_ })
    $observed = $null
    try { $observed = Call-Tool 'editor.observe' @{ max_entities = 512; max_logs = 8 } } catch {}
    $report = [pscustomobject]@{
        schema_version = 1
        status = if ($missing.Count -eq 0) { 'passed' } else { 'failed' }
        scene = $sceneUri
        textures_imported = $imported
        textures_skipped = $skipped
        entities = $sceneEntities.Count
        observe_entities = if ($observed -ne $null) { @($observed.entities).Count } else { 0 }
        required_missing = $missing
        script_refreshed = $scriptRefreshed
        recipe_apply = $applied
        recipe_counts = (Get-Content -LiteralPath (Join-Path $fixture 'level_summary.json') -Raw | ConvertFrom-Json).counts
    }
    [IO.File]::WriteAllText((Join-Path $Output 'authoring-report.json'), ($report | ConvertTo-Json -Depth 10))
    if ($missing.Count -ne 0) { throw "missing required entities: $($missing -join ', ')" }
    Write-Output "Mario authoring PASS: $($sceneEntities.Count) entities"

    $mcpProcess.StandardInput.Close()
    $mcpProcess.WaitForExit(10000) | Out-Null
}
finally {
    if ($mcpProcess -and -not $mcpProcess.HasExited) { try { Stop-Process -Id $mcpProcess.Id -Force } catch {} }
    Get-Process Editor -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    if ($editorProcess -and -not $editorProcess.HasExited) { try { Stop-Process -Id $editorProcess.Id -Force } catch {} }
}
