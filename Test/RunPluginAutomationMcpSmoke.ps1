param(
    [Parameter(Mandatory = $true)][string]$Editor,
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$Scene,
    [Parameter(Mandatory = $true)][string]$Plugin,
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
$scenePath = $Scene
$pluginPath = (Resolve-Path -LiteralPath $Plugin).Path
$mcpDll = (Resolve-Path -LiteralPath $McpDll).Path
New-Item -ItemType Directory -Force -Path $Output | Out-Null
$sessionPath = Join-Path $projectPath '.ailu/editor_session.json'
Remove-Item -LiteralPath $sessionPath -ErrorAction SilentlyContinue

$editorProcess = $null
try {
    $arguments = @("`"$projectFile`"", '--scene', $scenePath, '--automation-grant=all', '--plugin', "`"$pluginPath`"",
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
    $mcp = [System.Diagnostics.Process]::Start($psi)
    $requests = @(
        '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}',
        '{"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}}',
        '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"agent_probe.echo","arguments":{"message":"mcp"}}}'
    )
    foreach ($line in $requests) { $mcp.StandardInput.WriteLine($line) }
    $mcp.StandardInput.Close()
    $stdout = $mcp.StandardOutput.ReadToEnd()
    $stderr = $mcp.StandardError.ReadToEnd()
    $mcp.WaitForExit(15000) | Out-Null
    Set-Content -LiteralPath (Join-Path $Output 'mcp.stdout.jsonl') -Value $stdout -Encoding utf8
    Set-Content -LiteralPath (Join-Path $Output 'mcp.stderr.log') -Value $stderr -Encoding utf8

    $responses = @($stdout -split "`r?`n" | Where-Object { $_.Trim().Length -gt 0 } | ForEach-Object { $_ | ConvertFrom-Json })
    $tools = $responses | Where-Object { $_.id -eq 2 }
    $call = $responses | Where-Object { $_.id -eq 3 }
    if (-not $tools) { throw 'MCP tools/list response missing.' }
    $hasEcho = @($tools.result.tools | Where-Object { $_.name -eq 'agent_probe.echo' }).Count -eq 1
    if (-not $hasEcho) { throw 'MCP tools/list did not expose agent_probe.echo.' }
    if (-not $call -or $call.result.isError -ne $false) { throw 'MCP agent_probe.echo call failed.' }
    $text = $call.result.content[0].text
    if ($text -notmatch 'mcp') { throw "MCP echo result mismatch: $text" }

    Write-Output 'M1 PluginAutomationMcpSmoke: PASS'
    Write-Output "tools/list exposed agent_probe.echo; tools/call returned $text"
}
finally {
    if ($editorProcess -and -not $editorProcess.HasExited) {
        try { $editorProcess.CloseMainWindow() | Out-Null } catch {}
        if (-not $editorProcess.WaitForExit(10000)) {
            try { Stop-Process -Id $editorProcess.Id -Force } catch {}
        }
    }
}
