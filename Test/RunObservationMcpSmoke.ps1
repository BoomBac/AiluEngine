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
    $arguments = @("`"$projectFile`"", '--scene', $Scene, '--automation-grant=all',
        '--exit-after-frames', '1800')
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
        $mcpProcess.StandardInput.WriteLine(($request | ConvertTo-Json -Compress -Depth 30))
        $line = $mcpProcess.StandardOutput.ReadLine()
        if ($line -eq $null) { throw "MCP closed stdout while handling $method." }
        return ($line | ConvertFrom-Json)
    }

    $null = Invoke-Mcp 'initialize' @{}
    $capture = Invoke-Mcp 'tools/call' @{
        name = 'render.capture_view'
        arguments = @{ view_kind = 'game'; width = 320; height = 180; run_id = 'mcp-m2' }
    }
    if ($capture.result.isError -ne $false) { throw "render.capture_view failed: $($capture.result.content[0].text)" }
    $captureData = $capture.result.content[0].text | ConvertFrom-Json
    $captureId = [int]$captureData.capture_id
    if ($captureId -le 0) { throw 'render.capture_view returned no capture id.' }

    $state = 'waiting_render'
    for ($attempt = 0; $attempt -lt 240 -and $state -ne 'completed'; $attempt++) {
        Start-Sleep -Milliseconds 100
        $status = Invoke-Mcp 'tools/call' @{
            name = 'render.capture_view_status'
            arguments = @{ capture_id = $captureId }
        }
        if ($status.result.isError -ne $false) { throw "status failed: $($status.result.content[0].text)" }
        $statusData = $status.result.content[0].text | ConvertFrom-Json
        $state = [string]$statusData.state
        if ($state -in @('failed', 'cancelled')) { throw "capture ended as $state" }
    }
    if ($state -ne 'completed') { throw "capture did not complete: $state" }

    $read = Invoke-Mcp 'tools/call' @{
        name = 'render.capture_view_read'
        arguments = @{ capture_id = $captureId; max_bytes = 8388608 }
    }
    if ($read.result.isError -ne $false) { throw "read failed: $($read.result.content[0].text)" }
    $imageContent = @($read.result.content | Where-Object { $_.type -eq 'image' })
    if ($imageContent.Count -ne 1) { throw 'MCP response did not contain one image content item.' }
    $imageBytes = [Convert]::FromBase64String($imageContent[0].data)
    if ($imageBytes.Length -lt 8 -or $imageBytes[0] -ne 0x89 -or $imageBytes[1] -ne 0x50 -or
        $imageBytes[2] -ne 0x4E -or $imageBytes[3] -ne 0x47) {
        throw 'MCP image content is not a PNG.'
    }
    $imagePath = Join-Path $Output 'mcp-capture.png'
    [IO.File]::WriteAllBytes($imagePath, $imageBytes)
    $metadata = $read.result.content | Where-Object { $_.type -eq 'text' } | Select-Object -First 1
    $metadataJson = $metadata.text | ConvertFrom-Json
    if ($metadataJson.view_kind -ne 'game' -or $metadataJson.width -le 0 -or $metadataJson.height -le 0) {
        throw 'capture metadata is incomplete.'
    }

    $observe = Invoke-Mcp 'tools/call' @{
        name = 'editor.observe'
        arguments = @{ max_entities = 2; max_logs = 2 }
    }
    if ($observe.result.isError -ne $false) { throw "observe failed: $($observe.result.content[0].text)" }
    $observeData = $observe.result.content[0].text | ConvertFrom-Json
    if (@($observeData.entities).Count -gt 2 -or @($observeData.logs).Count -gt 2) {
        throw 'editor.observe exceeded its bounds.'
    }

    $mcpProcess.StandardInput.Close()
    $mcpProcess.WaitForExit(15000) | Out-Null
    Write-Output 'M2 ObservationMcpSmoke: PASS'
    Write-Output "capture=$captureId image=$($imageBytes.Length)B view=$($metadataJson.view_kind) $($metadataJson.width)x$($metadataJson.height)"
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
