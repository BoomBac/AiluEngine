[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$RuntimeDir = Join-Path $ProjectRoot 'runtime'
$StatePath = Join-Path $RuntimeDir 'state.json'
$TokenPath = Join-Path $RuntimeDir 'auth_token.txt'
$AgentTokensPath = Join-Path $RuntimeDir 'agent_tokens.json'
$ServerScript = Join-Path $ProjectRoot 'server.py'
$BlenderWorkerScript = Join-Path $ProjectRoot 'blender_worker.py'
$AutoStopScript = Join-Path $ProjectRoot 'auto-stop.ps1'

function Read-StateFile {
    if (-not (Test-Path $StatePath)) {
        return $null
    }
    try {
        return Get-Content $StatePath -Raw | ConvertFrom-Json
    } catch {
        Write-Warning "Runtime state file is unreadable: $StatePath"
        return $null
    }
}

function Test-ProjectServerInfo($ProcessInfo) {
    if (-not $ProcessInfo) {
        return $false
    }
    $commandLine = [string]$ProcessInfo.CommandLine
    return $commandLine -like "*$ServerScript*"
}

function Test-ProjectTunnelInfo($ProcessInfo, [string]$CloudflaredPath) {
    if (-not $ProcessInfo -or -not $CloudflaredPath) {
        return $false
    }
    $executablePath = [string]$ProcessInfo.ExecutablePath
    if (-not $executablePath) {
        return $false
    }
    $actualPath = [System.IO.Path]::GetFullPath($executablePath)
    $expectedPath = [System.IO.Path]::GetFullPath($CloudflaredPath)
    if ($actualPath -ine $expectedPath) {
        return $false
    }
    $commandLine = [string]$ProcessInfo.CommandLine
    return ($commandLine -like '*tunnel*') -and ($commandLine -like '*http://127.0.0.1:8765*')
}

function Test-ProjectWatchdogInfo($ProcessInfo) {
    if (-not $ProcessInfo) {
        return $false
    }
    $commandLine = [string]$ProcessInfo.CommandLine
    return $commandLine -like "*$AutoStopScript*"
}

function Stop-VerifiedServerProcess([int]$ProcessId, [string]$Kind) {
    if (-not $ProcessId -or $ProcessId -le 0) {
        return
    }
    $processInfo = Get-CimInstance Win32_Process -Filter "ProcessId=$ProcessId" -ErrorAction SilentlyContinue
    if (-not $processInfo) {
        Write-Host "$Kind (PID $ProcessId) is not running."
        return
    }
    if (-not (Test-ProjectServerInfo $processInfo)) {
        Write-Warning "PID $ProcessId does not match this project's MCP server process; leaving it untouched."
        return
    }
    try {
        Stop-Process -Id $ProcessId -Force -ErrorAction Stop
        Write-Host "Stopped $Kind (PID $ProcessId)."
    } catch {
        $message = $_.Exception.Message
        if ($message -notlike '*Cannot find a process*') {
            Write-Warning "Failed to stop $Kind (PID $ProcessId): $message"
        }
    }
}

function Stop-VerifiedTunnelProcess([int]$ProcessId, [string]$CloudflaredPath) {
    if (-not $ProcessId -or $ProcessId -le 0) {
        return
    }
    $processInfo = Get-CimInstance Win32_Process -Filter "ProcessId=$ProcessId" -ErrorAction SilentlyContinue
    if (-not $processInfo) {
        Write-Host "cloudflared tunnel (PID $ProcessId) is not running."
        return
    }
    if (-not (Test-ProjectTunnelInfo $processInfo $CloudflaredPath)) {
        Write-Warning "PID $ProcessId does not match this project's cloudflared tunnel process; leaving it untouched."
        return
    }
    try {
        Stop-Process -Id $ProcessId -Force -ErrorAction Stop
        Write-Host "Stopped cloudflared tunnel (PID $ProcessId)."
    } catch {
        $message = $_.Exception.Message
        if ($message -notlike '*Cannot find a process*') {
            Write-Warning "Failed to stop cloudflared tunnel (PID $ProcessId): $message"
        }
    }
}

function Stop-ProjectBlenderWorkerProcesses {
    $workers = Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object {
        $_.Name -match '^blender' -and ([string]$_.CommandLine) -like "*$BlenderWorkerScript*" -and ([string]$_.CommandLine) -like '*--background*'
    }
    foreach ($worker in $workers) {
        Stop-Process -Id $worker.ProcessId -Force -ErrorAction SilentlyContinue
        Write-Host "Stopped Blender read-only worker (PID $($worker.ProcessId))."
    }
}

function Stop-VerifiedWatchdogProcess([int]$ProcessId) {
    if (-not $ProcessId -or $ProcessId -le 0) {
        return
    }
    if ($ProcessId -eq $PID) {
        return
    }
    $processInfo = Get-CimInstance Win32_Process -Filter "ProcessId=$ProcessId" -ErrorAction SilentlyContinue
    if (-not $processInfo) {
        return
    }
    if (-not (Test-ProjectWatchdogInfo $processInfo)) {
        Write-Warning "PID $ProcessId does not match this project's auto-stop watchdog; leaving it untouched."
        return
    }
    try {
        Stop-Process -Id $ProcessId -Force -ErrorAction Stop
        Write-Host "Stopped auto-stop watchdog (PID $ProcessId)."
    } catch {
        $message = $_.Exception.Message
        if ($message -notlike '*Cannot find a process*') {
            Write-Warning "Failed to stop auto-stop watchdog (PID $ProcessId): $message"
        }
    }
}

$state = Read-StateFile
if (-not $state) {
    Write-Host 'No running Local MCP Test state was found.'
    if (Test-Path $StatePath) {
        Remove-Item $StatePath -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path $TokenPath) {
        Remove-Item $TokenPath -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path $AgentTokensPath) {
        Remove-Item $AgentTokensPath -Force -ErrorAction SilentlyContinue
    }
    Stop-ProjectBlenderWorkerProcesses
    exit 0
}

$watchdogPid = [int]$state.watchdog_pid
$tunnelPid = [int]$state.tunnel_pid
$serverPid = [int]$state.server_pid
$serverLauncherPid = [int]$state.server_launcher_pid
$cloudflaredPath = [string]$state.cloudflared_path

Stop-VerifiedWatchdogProcess -ProcessId $watchdogPid
Stop-VerifiedTunnelProcess -ProcessId $tunnelPid -CloudflaredPath $cloudflaredPath
Stop-VerifiedServerProcess -ProcessId $serverPid -Kind 'MCP server'
if ($serverLauncherPid -ne $serverPid) {
    Stop-VerifiedServerProcess -ProcessId $serverLauncherPid -Kind 'MCP server launcher'
}

Start-Sleep -Milliseconds 300
Stop-ProjectBlenderWorkerProcesses
Remove-Item $StatePath -Force -ErrorAction SilentlyContinue
Remove-Item $TokenPath -Force -ErrorAction SilentlyContinue
Remove-Item $AgentTokensPath -Force -ErrorAction SilentlyContinue
Write-Host 'Local MCP Test services stopped.'
