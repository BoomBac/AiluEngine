[CmdletBinding()]
param(
    [switch]$NoTunnel,
    [string]$ProvisioningProxy = '',
    [string]$TunnelProtocol = 'http2',
    [switch]$EnableBlender,
    [string]$BlenderFile = '',
    [string]$BlenderExe = '',
    [switch]$EnableAilu,
    [string]$AiluProject = '',
    [switch]$AllowAiluWrite,
    [switch]$AllowAiluCapture,
    [switch]$AllowAiluAssetWrite,
    [switch]$EnableMultiAgent,
    [string]$MaxBodyBytes = ''
)

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $ProjectRoot

$LogsDir = Join-Path $ProjectRoot 'logs'
$RuntimeDir = Join-Path $ProjectRoot 'runtime'
$StatePath = Join-Path $RuntimeDir 'state.json'
$TokenPath = Join-Path $RuntimeDir 'auth_token.txt'
$AgentTokensPath = Join-Path $RuntimeDir 'agent_tokens.json'
$VenvPython = Join-Path $ProjectRoot '.venv\Scripts\python.exe'
$ServerScript = Join-Path $ProjectRoot 'server.py'
$TestClient = Join-Path $ProjectRoot 'test_client.py'
$AutoStopScript = Join-Path $ProjectRoot 'auto-stop.ps1'
$QuickProxyScript = Join-Path $ProjectRoot 'tunnel_proxy.py'
$LocalBaseUrl = 'http://127.0.0.1:8765'
$LocalMcpUrl = 'http://127.0.0.1:8765/mcp'
$AutoStopSeconds = 30 * 60

New-Item -ItemType Directory -Force -Path $LogsDir, $RuntimeDir | Out-Null

if (-not (Test-Path $VenvPython)) {
    throw 'Virtual environment not found. Run .\setup.ps1 first.'
}

$currentIdentity = [Security.Principal.WindowsIdentity]::GetCurrent()
$currentPrincipal = New-Object Security.Principal.WindowsPrincipal($currentIdentity)
if ($currentPrincipal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Refusing to start from an elevated administrator shell. Use a normal user PowerShell.'
}

function Resolve-CloudflaredPath {
    $localPath = Join-Path $ProjectRoot 'tools\cloudflared.exe'
    if (Test-Path $localPath) {
        return $localPath
    }
    $command = Get-Command cloudflared -ErrorAction SilentlyContinue
    if ($command) {
        return $command.Source
    }
    throw 'cloudflared not found. Place the official cloudflared.exe in tools\ or install it first.'
}

if (-not $NoTunnel) {
    $CloudflaredPath = Resolve-CloudflaredPath
} else {
    $CloudflaredPath = ''
}

$BlenderEnabledFlag = ''
$ResolvedBlenderFile = ''
$ResolvedBlenderExe = ''
if ($EnableBlender) {
    if (-not $BlenderFile) {
        throw 'BlenderFile is required when EnableBlender is set.'
    }
    if (-not (Test-Path -LiteralPath $BlenderFile)) {
        throw "Blender scene file not found: $BlenderFile"
    }
    $ResolvedBlenderFile = (Resolve-Path -LiteralPath $BlenderFile).Path
    if ($BlenderExe) {
        if (-not (Test-Path -LiteralPath $BlenderExe)) {
            throw "Blender executable not found: $BlenderExe"
        }
        $ResolvedBlenderExe = (Resolve-Path -LiteralPath $BlenderExe).Path
    } elseif (Get-Command blender -ErrorAction SilentlyContinue) {
        $ResolvedBlenderExe = (Get-Command blender).Source
    } elseif (Test-Path -LiteralPath 'D:\blender5.0\blender.exe') {
        $ResolvedBlenderExe = 'D:\blender5.0\blender.exe'
    } else {
        throw 'Blender executable not found. Pass -BlenderExe or install blender on PATH.'
    }
    $BlenderEnabledFlag = '1'
}

$AiluEnabledFlag = ''
$ResolvedAiluProject = ''
$AiluAllowWriteFlag = '0'
$AiluAllowCaptureFlag = '0'
$AiluAllowAssetWriteFlag = '0'
if ($AllowAiluWrite -and -not $EnableAilu) {
    throw 'AllowAiluWrite requires EnableAilu.'
}
if ($AllowAiluCapture -and -not $EnableAilu) {
    throw 'AllowAiluCapture requires EnableAilu.'
}
if ($AllowAiluAssetWrite -and -not $EnableAilu) {
    throw 'AllowAiluAssetWrite requires EnableAilu.'
}
if ($EnableAilu) {
    if (-not $AiluProject) {
        throw 'AiluProject is required when EnableAilu is set.'
    }
    if (-not (Test-Path -LiteralPath $AiluProject)) {
        throw "Ailu project path not found: $AiluProject"
    }
    $ResolvedAiluProject = (Resolve-Path -LiteralPath $AiluProject).Path
    if (Test-Path -LiteralPath $ResolvedAiluProject -PathType Leaf) {
        if ([System.IO.Path]::GetExtension($ResolvedAiluProject) -ine '.ailuproject') {
            throw 'AiluProject must be a project directory or a .ailuproject file.'
        }
    } elseif (-not (Test-Path -LiteralPath $ResolvedAiluProject -PathType Container)) {
        throw 'AiluProject must be a project directory or a .ailuproject file.'
    }
    $AiluEnabledFlag = '1'
    if ($AllowAiluWrite) {
        $AiluAllowWriteFlag = '1'
    }
    if ($AllowAiluCapture) {
        $AiluAllowCaptureFlag = '1'
    }
    if ($AllowAiluAssetWrite) {
        $AiluAllowAssetWriteFlag = '1'
    }
}
if ($MaxBodyBytes) {
    $parsedMaxBodyBytes = 0
    if (-not [int]::TryParse($MaxBodyBytes, [ref]$parsedMaxBodyBytes) -or $parsedMaxBodyBytes -le 0 -or $parsedMaxBodyBytes -gt 524288) {
        throw 'MaxBodyBytes must be an integer between 1 and 524288.'
    }
    $MaxBodyBytes = [string]$parsedMaxBodyBytes
}
$MultiAgentEnabledFlag = ''
if ($EnableMultiAgent) {
    $MultiAgentEnabledFlag = '1'
}

function Read-StateFile {
    if (-not (Test-Path $StatePath)) {
        return $null
    }
    try {
        return Get-Content $StatePath -Raw | ConvertFrom-Json
    } catch {
        return $null
    }
}

function Save-StateFile($StateObject) {
    $StateObject | ConvertTo-Json -Depth 5 | Set-Content -Path $StatePath -Encoding UTF8
}

function Test-ProjectServerInfo($ProcessInfo) {
    if (-not $ProcessInfo) {
        return $false
    }
    $commandLine = [string]$ProcessInfo.CommandLine
    return $commandLine -like "*$ServerScript*"
}

function Test-ProjectTunnelInfo($ProcessInfo, [string]$ExpectedPath) {
    if (-not $ProcessInfo -or -not $ExpectedPath) {
        return $false
    }
    $executablePath = [string]$ProcessInfo.ExecutablePath
    if (-not $executablePath) {
        return $false
    }
    $actualPath = [System.IO.Path]::GetFullPath($executablePath)
    $fullExpectedPath = [System.IO.Path]::GetFullPath($ExpectedPath)
    if ($actualPath -ine $fullExpectedPath) {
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

function Get-ProjectServerProcessInfo([int]$ProcessId) {
    if (-not $ProcessId -or $ProcessId -le 0) {
        return $null
    }
    $processInfo = Get-CimInstance Win32_Process -Filter "ProcessId=$ProcessId" -ErrorAction SilentlyContinue
    if ($processInfo -and (Test-ProjectServerInfo $processInfo)) {
        return $processInfo
    }
    return $null
}

function Test-ProjectServerPidAlive([int]$LauncherPid, [int]$ServerPid) {
    if (Get-ProjectServerProcessInfo $ServerPid) {
        return $true
    }
    if ($LauncherPid -ne $ServerPid -and (Get-ProjectServerProcessInfo $LauncherPid)) {
        return $true
    }
    return $false
}

function Test-LocalPortInUse([int]$Port) {
    $listener = $null
    try {
        $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $Port)
        $listener.Start()
        return $false
    } catch {
        return $true
    } finally {
        if ($listener) {
            try {
                $listener.Stop()
            } catch {
            }
        }
    }
}

function Test-TcpPortOpen([string]$TargetHost, [int]$TargetPort) {
    $client = $null
    try {
        $client = [System.Net.Sockets.TcpClient]::new()
        $connectTask = $client.ConnectAsync($TargetHost, $TargetPort)
        if ($connectTask.Wait(300) -and $client.Connected) {
            return $true
        }
        return $false
    } catch {
        return $false
    } finally {
        if ($client) {
            $client.Dispose()
        }
    }
}

function Stop-QuickProxyProcesses {
    $proxyProcesses = Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object {
        $_.Name -match '^python' -and ([string]$_.CommandLine) -like "*$QuickProxyScript*"
    }
    foreach ($proxyProcess in $proxyProcesses) {
        Stop-Process -Id $proxyProcess.ProcessId -Force -ErrorAction SilentlyContinue
    }
}

function New-AuthToken {
    $token = & $VenvPython -c "import secrets; print(secrets.token_urlsafe(32))"
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to generate a bearer token with the secrets module.'
    }
    $token = ([string]$token).Trim()
    if ([System.Text.Encoding]::UTF8.GetByteCount($token) -lt 32) {
        throw 'Generated bearer token is shorter than 32 bytes (256 bits).'
    }
    return $token
}

function Write-AuthTokenFile([string]$Token) {
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($TokenPath, $Token, $utf8NoBom)
    $userSid = [System.Security.Principal.WindowsIdentity]::GetCurrent().User
    $acl = New-Object System.Security.AccessControl.FileSecurity
    $acl.SetAccessRuleProtection($true, $false)
    $rule = New-Object System.Security.AccessControl.FileSystemAccessRule(
        $userSid,
        [System.Security.AccessControl.FileSystemRights]::FullControl,
        [System.Security.AccessControl.AccessControlType]::Allow
    )
    $acl.AddAccessRule($rule)
    Set-Acl -Path $TokenPath -AclObject $acl
}

function Write-AgentTokensFile($TokensObject) {
    $json = $TokensObject | ConvertTo-Json -Depth 5
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($AgentTokensPath, $json, $utf8NoBom)
    $userSid = [System.Security.Principal.WindowsIdentity]::GetCurrent().User
    $acl = New-Object System.Security.AccessControl.FileSecurity
    $acl.SetAccessRuleProtection($true, $false)
    $rule = New-Object System.Security.AccessControl.FileSystemAccessRule(
        $userSid,
        [System.Security.AccessControl.FileSystemRights]::FullControl,
        [System.Security.AccessControl.AccessControlType]::Allow
    )
    $acl.AddAccessRule($rule)
    Set-Acl -Path $AgentTokensPath -AclObject $acl
}

function Stop-ProjectServerProcesses([int]$LauncherPid, [int]$ServerPid) {
    foreach ($processId in @($ServerPid, $LauncherPid)) {
        if (-not $processId -or $processId -le 0) {
            continue
        }
        $processInfo = Get-ProjectServerProcessInfo $processId
        if ($processInfo) {
            Stop-Process -Id $processId -Force -ErrorAction SilentlyContinue
        }
    }
    $deadline = (Get-Date).AddSeconds(5)
    while ((Get-Date) -lt $deadline) {
        if (-not (Test-LocalPortInUse 8765)) {
            return
        }
        Start-Sleep -Milliseconds 200
    }
}

function Start-ProjectServer(
    [string]$AllowedHost,
    [string]$AllowedOrigin,
    [string]$BearerToken,
    [string]$EnableBlenderFlag = '',
    [string]$BlenderSceneFile = '',
    [string]$BlenderExecutable = '',
    [string]$EnableAiluFlag = '',
    [string]$AiluProjectPath = '',
    [string]$AllowAiluWriteFlag = '0',
    [string]$AllowAiluCaptureFlag = '0',
    [string]$AllowAiluAssetWriteFlag = '0',
    [string]$EnableMultiAgentFlag = '',
    [string]$RequestBodyLimit = ''
) {
    $savedHosts = $env:MCP_ALLOWED_HOSTS
    $savedOrigins = $env:MCP_ALLOWED_ORIGINS
    $savedToken = $env:MCP_BEARER_TOKEN
    $savedEnableBlender = $env:MCP_ENABLE_BLENDER
    $savedBlenderFile = $env:MCP_BLENDER_FILE
    $savedBlenderExe = $env:MCP_BLENDER_EXE
    $savedEnableAilu = $env:MCP_ENABLE_AILU
    $savedAiluProject = $env:MCP_AILU_PROJECT
    $savedAllowAiluWrite = $env:MCP_AILU_ALLOW_WRITE
    $savedAllowAiluCapture = $env:MCP_AILU_ALLOW_CAPTURE
    $savedAllowAiluAssetWrite = $env:MCP_AILU_ALLOW_ASSET_WRITE
    $savedEnableMultiAgent = $env:MCP_ENABLE_MULTI_AGENT
    $savedAgentTokensFile = $env:MCP_AGENT_TOKENS_FILE
    $savedAgentTokensJson = $env:MCP_AGENT_TOKENS_JSON
    $savedMaxBodyBytes = $env:MCP_MAX_BODY_BYTES
    try {
        if ($AllowedHost) {
            $env:MCP_ALLOWED_HOSTS = $AllowedHost
        } else {
            Remove-Item Env:MCP_ALLOWED_HOSTS -ErrorAction SilentlyContinue
        }
        if ($AllowedOrigin) {
            $env:MCP_ALLOWED_ORIGINS = $AllowedOrigin
        } else {
            Remove-Item Env:MCP_ALLOWED_ORIGINS -ErrorAction SilentlyContinue
        }
        $env:MCP_BEARER_TOKEN = $BearerToken
        if ($EnableBlenderFlag -eq '1') {
            $env:MCP_ENABLE_BLENDER = '1'
            $env:MCP_BLENDER_FILE = $BlenderSceneFile
            if ($BlenderExecutable) {
                $env:MCP_BLENDER_EXE = $BlenderExecutable
            } else {
                Remove-Item Env:MCP_BLENDER_EXE -ErrorAction SilentlyContinue
            }
        } else {
            Remove-Item Env:MCP_ENABLE_BLENDER -ErrorAction SilentlyContinue
            Remove-Item Env:MCP_BLENDER_FILE -ErrorAction SilentlyContinue
            Remove-Item Env:MCP_BLENDER_EXE -ErrorAction SilentlyContinue
        }
        if ($EnableAiluFlag -eq '1') {
            $env:MCP_ENABLE_AILU = '1'
            $env:MCP_AILU_PROJECT = $AiluProjectPath
            $env:MCP_AILU_ALLOW_WRITE = $AllowAiluWriteFlag
            $env:MCP_AILU_ALLOW_CAPTURE = $AllowAiluCaptureFlag
            $env:MCP_AILU_ALLOW_ASSET_WRITE = $AllowAiluAssetWriteFlag
        } else {
            Remove-Item Env:MCP_ENABLE_AILU -ErrorAction SilentlyContinue
            Remove-Item Env:MCP_AILU_PROJECT -ErrorAction SilentlyContinue
            Remove-Item Env:MCP_AILU_ALLOW_WRITE -ErrorAction SilentlyContinue
            Remove-Item Env:MCP_AILU_ALLOW_CAPTURE -ErrorAction SilentlyContinue
            Remove-Item Env:MCP_AILU_ALLOW_ASSET_WRITE -ErrorAction SilentlyContinue
        }
        if ($EnableMultiAgentFlag -eq '1') {
            $env:MCP_ENABLE_MULTI_AGENT = '1'
            $env:MCP_AGENT_TOKENS_FILE = $AgentTokensPath
            Remove-Item Env:MCP_AGENT_TOKENS_JSON -ErrorAction SilentlyContinue
        } else {
            Remove-Item Env:MCP_ENABLE_MULTI_AGENT -ErrorAction SilentlyContinue
            Remove-Item Env:MCP_AGENT_TOKENS_FILE -ErrorAction SilentlyContinue
            Remove-Item Env:MCP_AGENT_TOKENS_JSON -ErrorAction SilentlyContinue
        }
        if ($RequestBodyLimit) {
            $env:MCP_MAX_BODY_BYTES = $RequestBodyLimit
        } else {
            Remove-Item Env:MCP_MAX_BODY_BYTES -ErrorAction SilentlyContinue
        }
        $serverStdout = Join-Path $LogsDir 'server.stdout.log'
        $serverStderr = Join-Path $LogsDir 'server.stderr.log'
        $auditLog = Join-Path $LogsDir 'audit.jsonl'
        Remove-Item $serverStdout, $serverStderr -Force -ErrorAction SilentlyContinue
        Remove-Item $auditLog -Force -ErrorAction SilentlyContinue
        $process = Start-Process -FilePath $VenvPython -ArgumentList @('-u', $ServerScript) -WorkingDirectory $ProjectRoot -WindowStyle Hidden -RedirectStandardOutput $serverStdout -RedirectStandardError $serverStderr -PassThru
    } finally {
        if ($null -eq $savedHosts) {
            Remove-Item Env:MCP_ALLOWED_HOSTS -ErrorAction SilentlyContinue
        } else {
            $env:MCP_ALLOWED_HOSTS = $savedHosts
        }
        if ($null -eq $savedOrigins) {
            Remove-Item Env:MCP_ALLOWED_ORIGINS -ErrorAction SilentlyContinue
        } else {
            $env:MCP_ALLOWED_ORIGINS = $savedOrigins
        }
        if ($null -eq $savedToken) {
            Remove-Item Env:MCP_BEARER_TOKEN -ErrorAction SilentlyContinue
        } else {
            $env:MCP_BEARER_TOKEN = $savedToken
        }
        if ($null -eq $savedEnableBlender) {
            Remove-Item Env:MCP_ENABLE_BLENDER -ErrorAction SilentlyContinue
        } else {
            $env:MCP_ENABLE_BLENDER = $savedEnableBlender
        }
        if ($null -eq $savedBlenderFile) {
            Remove-Item Env:MCP_BLENDER_FILE -ErrorAction SilentlyContinue
        } else {
            $env:MCP_BLENDER_FILE = $savedBlenderFile
        }
        if ($null -eq $savedBlenderExe) {
            Remove-Item Env:MCP_BLENDER_EXE -ErrorAction SilentlyContinue
        } else {
            $env:MCP_BLENDER_EXE = $savedBlenderExe
        }
        if ($null -eq $savedEnableAilu) {
            Remove-Item Env:MCP_ENABLE_AILU -ErrorAction SilentlyContinue
        } else {
            $env:MCP_ENABLE_AILU = $savedEnableAilu
        }
        if ($null -eq $savedAiluProject) {
            Remove-Item Env:MCP_AILU_PROJECT -ErrorAction SilentlyContinue
        } else {
            $env:MCP_AILU_PROJECT = $savedAiluProject
        }
        if ($null -eq $savedAllowAiluWrite) {
            Remove-Item Env:MCP_AILU_ALLOW_WRITE -ErrorAction SilentlyContinue
        } else {
            $env:MCP_AILU_ALLOW_WRITE = $savedAllowAiluWrite
        }
        if ($null -eq $savedAllowAiluCapture) {
            Remove-Item Env:MCP_AILU_ALLOW_CAPTURE -ErrorAction SilentlyContinue
        } else {
            $env:MCP_AILU_ALLOW_CAPTURE = $savedAllowAiluCapture
        }
        if ($null -eq $savedAllowAiluAssetWrite) {
            Remove-Item Env:MCP_AILU_ALLOW_ASSET_WRITE -ErrorAction SilentlyContinue
        } else {
            $env:MCP_AILU_ALLOW_ASSET_WRITE = $savedAllowAiluAssetWrite
        }
        if ($null -eq $savedEnableMultiAgent) {
            Remove-Item Env:MCP_ENABLE_MULTI_AGENT -ErrorAction SilentlyContinue
        } else {
            $env:MCP_ENABLE_MULTI_AGENT = $savedEnableMultiAgent
        }
        if ($null -eq $savedAgentTokensFile) {
            Remove-Item Env:MCP_AGENT_TOKENS_FILE -ErrorAction SilentlyContinue
        } else {
            $env:MCP_AGENT_TOKENS_FILE = $savedAgentTokensFile
        }
        if ($null -eq $savedAgentTokensJson) {
            Remove-Item Env:MCP_AGENT_TOKENS_JSON -ErrorAction SilentlyContinue
        } else {
            $env:MCP_AGENT_TOKENS_JSON = $savedAgentTokensJson
        }
        if ($null -eq $savedMaxBodyBytes) {
            Remove-Item Env:MCP_MAX_BODY_BYTES -ErrorAction SilentlyContinue
        } else {
            $env:MCP_MAX_BODY_BYTES = $savedMaxBodyBytes
        }
    }
    Start-Sleep -Milliseconds 400
    if ($process.HasExited) {
        throw "MCP server exited immediately (exit code $($process.ExitCode)). See logs\server.stderr.log."
    }
    $child = $null
    for ($attempt = 0; $attempt -lt 10 -and -not $child; $attempt++) {
        $child = Get-CimInstance Win32_Process -Filter "ParentProcessId=$($process.Id)" -ErrorAction SilentlyContinue | Where-Object { Test-ProjectServerInfo $_ } | Select-Object -First 1
        if (-not $child) {
            Start-Sleep -Milliseconds 200
        }
    }
    $actualServerPid = if ($child) { [int]$child.ProcessId } else { [int]$process.Id }
    return [pscustomobject]@{
        LauncherPid = [int]$process.Id
        ServerPid = $actualServerPid
    }
}

function Invoke-ProbeQuietly([string]$Url, [int]$TimeoutSeconds = 5) {
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $VenvPython $TestClient --url $Url --probe --timeout $TimeoutSeconds 1>$null 2>$null
        return ($LASTEXITCODE -eq 0)
    } finally {
        $ErrorActionPreference = $previousPreference
    }
}

function Wait-LocalMcpEndpoint([int]$TimeoutSeconds, [int]$LauncherPid, [int]$ServerPid) {
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        if (-not (Test-ProjectServerPidAlive $LauncherPid $ServerPid)) {
            throw 'MCP server exited before the local endpoint became ready. See logs\server.stderr.log.'
        }
        if (Invoke-ProbeQuietly -Url $LocalMcpUrl -TimeoutSeconds 5) {
            return $true
        }
        Start-Sleep -Milliseconds 700
    }
    return $false
}

function Start-TunnelAndGetUrl {
    $tunnelStdout = Join-Path $LogsDir 'tunnel.stdout.log'
    $tunnelStderr = Join-Path $LogsDir 'tunnel.stderr.log'
    $proxyStdout = Join-Path $LogsDir 'quick_proxy.stdout.log'
    $proxyStderr = Join-Path $LogsDir 'quick_proxy.stderr.log'
    $proxyPort = 0
    $maxAttempts = 5
    try {
        if ($ProvisioningProxy) {
            if (-not (Test-Path $QuickProxyScript)) {
                throw 'tunnel_proxy.py not found.'
            }
            Remove-Item $proxyStdout, $proxyStderr -Force -ErrorAction SilentlyContinue
            Start-Process -FilePath $VenvPython -ArgumentList @('-u', $QuickProxyScript, '--proxy-url', $ProvisioningProxy) -WorkingDirectory $ProjectRoot -WindowStyle Hidden -RedirectStandardOutput $proxyStdout -RedirectStandardError $proxyStderr -PassThru | Out-Null
            $proxyDeadline = (Get-Date).AddSeconds(15)
            while ((Get-Date) -lt $proxyDeadline) {
                if (Test-Path $proxyStdout) {
                    $proxyOutput = [string](Get-Content $proxyStdout -Raw -ErrorAction SilentlyContinue)
                    $proxyMatch = [regex]::Match($proxyOutput, 'READY\s+(\d+)')
                    if ($proxyMatch.Success) {
                        $proxyPort = [int]$proxyMatch.Groups[1].Value
                        break
                    }
                }
                Start-Sleep -Milliseconds 200
            }
            if ($proxyPort -le 0) {
                throw 'Failed to start the local Quick Tunnel provisioning proxy. See logs\quick_proxy.stderr.log.'
            }
            Write-Host "Using local provisioning proxy: $ProvisioningProxy"
        }
        for ($attempt = 1; $attempt -le $maxAttempts; $attempt++) {
            Remove-Item $tunnelStdout, $tunnelStderr -Force -ErrorAction SilentlyContinue
            $tunnelArgs = @('tunnel', '--no-autoupdate')
            if ($TunnelProtocol) {
                $tunnelArgs += @('--protocol', $TunnelProtocol)
            }
            if ($proxyPort -gt 0) {
                $tunnelArgs += @('--quick-service', "http://127.0.0.1:$proxyPort")
            }
            $tunnelArgs += @('--url', $LocalBaseUrl)
            $process = Start-Process -FilePath $CloudflaredPath -ArgumentList $tunnelArgs -WorkingDirectory $ProjectRoot -WindowStyle Hidden -RedirectStandardOutput $tunnelStdout -RedirectStandardError $tunnelStderr -PassThru
            $deadline = (Get-Date).AddSeconds(90)
            $publicBaseUrl = $null
            $processExited = $false
            while ((Get-Date) -lt $deadline) {
                Start-Sleep -Milliseconds 500
                foreach ($logPath in @($tunnelStderr, $tunnelStdout)) {
                    if (Test-Path $logPath) {
                        $content = Get-Content $logPath -Raw -ErrorAction SilentlyContinue
                        if ($content) {
                            $match = [regex]::Match($content, 'https://[a-zA-Z0-9-]+\.trycloudflare\.com')
                            if ($match.Success) {
                                $publicBaseUrl = $match.Value
                                break
                            }
                        }
                    }
                }
                if ($publicBaseUrl) {
                    break
                }
                $process.Refresh()
                if ($process.HasExited) {
                    $processExited = $true
                    break
                }
            }
            if ($publicBaseUrl) {
                return [pscustomobject]@{
                    Process = $process
                    PublicBaseUrl = $publicBaseUrl.TrimEnd('/')
                }
            }
            if (-not $processExited) {
                Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
                throw 'Timed out waiting for the cloudflared Quick Tunnel URL. See logs\tunnel.stderr.log.'
            }
            $tunnelLog = ''
            if (Test-Path $tunnelStderr) {
                $tunnelLog = [string](Get-Content $tunnelStderr -Raw -ErrorAction SilentlyContinue)
            }
            $isRateLimited = $tunnelLog -match 'quick tunnel provisioning failed with status 429|status 429|rate.?limit'
            if ($isRateLimited -and $attempt -lt $maxAttempts) {
                $minDelay = [int][Math]::Min(45, 5 * [Math]::Pow(2, $attempt - 1))
                $maxDelay = [int][Math]::Min(60, 10 * [Math]::Pow(2, $attempt - 1))
                $delaySeconds = Get-Random -Minimum $minDelay -Maximum ($maxDelay + 1)
                Write-Host "Cloudflare rate limited Quick Tunnel provisioning (HTTP 429); retrying in $delaySeconds seconds (attempt $attempt/$maxAttempts)..."
                Start-Sleep -Seconds $delaySeconds
                continue
            }
            if ($isRateLimited) {
                throw "Cloudflare rate limited Quick Tunnel provisioning after $maxAttempts attempts (HTTP 429). Try again later."
            }
            $exitCode = 'unknown'
            if ($null -ne $process.ExitCode) {
                $exitCode = $process.ExitCode
            }
            throw "cloudflared exited before printing a Quick Tunnel URL (exit code $exitCode). See logs\tunnel.stderr.log."
        }
        throw 'Timed out waiting for the cloudflared Quick Tunnel URL.'
    } finally {
        if ($proxyPort -gt 0) {
            Stop-QuickProxyProcesses
        }
    }
}

function Wait-PublicDnsReady([string]$PublicHost, [int]$TimeoutSeconds) {
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    $dohUrl = "https://cloudflare-dns.com/dns-query?name=$PublicHost&type=A"
    while ((Get-Date) -lt $deadline) {
        try {
            $response = Invoke-RestMethod -Uri $dohUrl -Headers @{ Accept = 'application/dns-json' } -TimeoutSec 10 -ErrorAction Stop
            $answers = @($response.Answer)
            $hasIpv4 = $false
            foreach ($answer in $answers) {
                if ($answer.type -eq 1 -and [string]$answer.data -match '^\d+\.\d+\.\d+\.\d+$') {
                    $hasIpv4 = $true
                    break
                }
            }
            if ($hasIpv4) {
                return $true
            }
        } catch {
        }
        Start-Sleep -Seconds 2
    }
    return $false
}

function Wait-PublicMcpEndpoint([string]$Url, [int]$TimeoutSeconds, [int]$TunnelPid) {
    $publicHost = ([Uri]$Url).Host
    if (-not (Wait-PublicDnsReady -PublicHost $publicHost -TimeoutSeconds 300)) {
        return $false
    }
    Clear-DnsClientCache -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 500
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        $tunnelInfo = Get-CimInstance Win32_Process -Filter "ProcessId=$TunnelPid" -ErrorAction SilentlyContinue
        if (-not $tunnelInfo) {
            return $false
        }
        if (Invoke-ProbeQuietly -Url $Url -TimeoutSeconds 5) {
            return $true
        }
        Start-Sleep -Milliseconds 1500
    }
    return $false
}

function Start-AutoStopWatchdog([string]$RunId, [int]$DelaySeconds) {
    if (-not (Test-Path $AutoStopScript)) {
        throw 'auto-stop.ps1 not found.'
    }
    $watchdogCommand = Get-Command powershell.exe -ErrorAction SilentlyContinue
    if (-not $watchdogCommand) {
        throw 'powershell.exe not found for the auto-stop watchdog.'
    }
    $watchdogArgs = @(
        '-NoProfile', '-NonInteractive', '-WindowStyle', 'Hidden', '-ExecutionPolicy', 'Bypass',
        '-File', $AutoStopScript,
        '-ProjectRoot', $ProjectRoot,
        '-RunId', $RunId,
        '-DelaySeconds', [string]$DelaySeconds
    )
    $process = Start-Process -FilePath $watchdogCommand.Source -ArgumentList $watchdogArgs -WorkingDirectory $ProjectRoot -WindowStyle Hidden -PassThru
    return [int]$process.Id
}

function Stop-ProjectWatchdogProcess([int]$WatchdogPid) {
    if (-not $WatchdogPid -or $WatchdogPid -le 0) {
        return
    }
    $processInfo = Get-CimInstance Win32_Process -Filter "ProcessId=$WatchdogPid" -ErrorAction SilentlyContinue
    if ($processInfo -and (Test-ProjectWatchdogInfo $processInfo)) {
        Stop-Process -Id $WatchdogPid -Force -ErrorAction SilentlyContinue
    }
}

if (-not $NoTunnel -and -not $ProvisioningProxy) {
    if ($env:HTTPS_PROXY) {
        $ProvisioningProxy = $env:HTTPS_PROXY
    } elseif ($env:HTTP_PROXY) {
        $ProvisioningProxy = $env:HTTP_PROXY
    } elseif (Test-TcpPortOpen '127.0.0.1' 7890) {
        $ProvisioningProxy = 'http://127.0.0.1:7890'
    }
}

$existingState = Read-StateFile
if ($existingState) {
    $existingServerAlive = Test-ProjectServerPidAlive ([int]$existingState.server_launcher_pid) ([int]$existingState.server_pid)
    $existingTunnelInfo = $null
    $existingTunnelPid = [int]$existingState.tunnel_pid
    if ($existingTunnelPid -gt 0) {
        $existingTunnelInfo = Get-CimInstance Win32_Process -Filter "ProcessId=$existingTunnelPid" -ErrorAction SilentlyContinue
    }
    $existingTunnelAlive = Test-ProjectTunnelInfo $existingTunnelInfo ([string]$existingState.cloudflared_path)
    $existingIsLocalOnly = [string]::IsNullOrEmpty([string]$existingState.public_url)
    $canReuse = $false
    if ($existingServerAlive) {
        if ($NoTunnel -and $existingIsLocalOnly) {
            $canReuse = $true
        } elseif (-not $NoTunnel -and -not $existingIsLocalOnly -and $existingTunnelAlive) {
            $canReuse = $true
        }
    }
    if ($canReuse) {
        if (Invoke-ProbeQuietly -Url $LocalMcpUrl -TimeoutSeconds 5) {
            if ($NoTunnel) {
                Write-Host 'Local MCP Test is already running in local-only mode.'
                Write-Host "Local MCP Endpoint:  $LocalMcpUrl"
                Write-Host "Bearer token file:   $TokenPath"
                Write-Host "Server PID: $($existingState.server_pid)"
                exit 0
            }
            $nowEpoch = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
            $remainingSeconds = [int]([long]$existingState.auto_stop_epoch - $nowEpoch)
            if ($remainingSeconds -gt 0) {
                $existingWatchdogPid = [int]$existingState.watchdog_pid
                $existingWatchdogInfo = $null
                if ($existingWatchdogPid -gt 0) {
                    $existingWatchdogInfo = Get-CimInstance Win32_Process -Filter "ProcessId=$existingWatchdogPid" -ErrorAction SilentlyContinue
                }
                if (-not (Test-ProjectWatchdogInfo $existingWatchdogInfo)) {
                    $newWatchdogPid = Start-AutoStopWatchdog -RunId ([string]$existingState.run_id) -DelaySeconds $remainingSeconds
                    $existingState.watchdog_pid = $newWatchdogPid
                    Save-StateFile $existingState
                }
                $autoStopLocal = [DateTimeOffset]::FromUnixTimeSeconds([long]$existingState.auto_stop_epoch).LocalDateTime.ToString('yyyy-MM-dd HH:mm:ss')
                Write-Host 'Local MCP Test is already running.'
                Write-Host "Local MCP Endpoint:  $($existingState.local_url)"
                Write-Host "Public MCP Endpoint: $($existingState.public_url)"
                Write-Host "Bearer token file:   $TokenPath"
                Write-Host "Auto stop at:        $autoStopLocal"
                Write-Host "Server PID: $($existingState.server_pid), Tunnel PID: $($existingState.tunnel_pid), Watchdog PID: $($existingState.watchdog_pid)"
                exit 0
            }
            Write-Host 'Existing public tunnel reached the 30-minute limit; restarting...'
        }
    }
    Write-Host 'Found stale or incomplete runtime state; cleaning up project processes...'
    & (Join-Path $ProjectRoot 'stop.ps1')
}

if (Test-LocalPortInUse 8765) {
    throw 'Port 8765 is already in use by another process. Refusing to start.'
}

$runId = [guid]::NewGuid().ToString('N')
$startedAt = (Get-Date).ToUniversalTime().ToString('o')
$bearerToken = New-AuthToken
if ($MultiAgentEnabledFlag -eq '1') {
    $observerToken = New-AuthToken
    $builderOneToken = New-AuthToken
    $builderTwoToken = New-AuthToken
    Write-AgentTokensFile ([pscustomobject]@{
        agents = @(
            [pscustomobject]@{ agent_id = 'observer-1'; role = 'observer'; token = $observerToken },
            [pscustomobject]@{ agent_id = 'builder-1'; role = 'builder'; token = $builderOneToken },
            [pscustomobject]@{ agent_id = 'builder-2'; role = 'builder'; token = $builderTwoToken }
        )
    })
    $bearerToken = $builderOneToken
} else {
    Remove-Item $AgentTokensPath -Force -ErrorAction SilentlyContinue
}
Write-AuthTokenFile $bearerToken

$serverLauncherPid = 0
$serverPid = 0
$tunnelPid = 0
$watchdogPid = 0
$publicBaseUrl = ''
$publicHost = ''
$publicMcpUrl = ''
$autoStopEpoch = [long]0
$autoStopIso = ''

try {
    Write-Host 'Starting MCP server...'
    $serverInfo = Start-ProjectServer -AllowedHost '' -AllowedOrigin '' -BearerToken $bearerToken -EnableBlenderFlag $BlenderEnabledFlag -BlenderSceneFile $ResolvedBlenderFile -BlenderExecutable $ResolvedBlenderExe -EnableAiluFlag $AiluEnabledFlag -AiluProjectPath $ResolvedAiluProject -AllowAiluWriteFlag $AiluAllowWriteFlag -AllowAiluCaptureFlag $AiluAllowCaptureFlag -AllowAiluAssetWriteFlag $AiluAllowAssetWriteFlag -EnableMultiAgentFlag $MultiAgentEnabledFlag -RequestBodyLimit $MaxBodyBytes
    $serverLauncherPid = [int]$serverInfo.LauncherPid
    $serverPid = [int]$serverInfo.ServerPid
    Save-StateFile ([pscustomobject]@{
        run_id = $runId
        project_root = $ProjectRoot
        server_launcher_pid = $serverLauncherPid
        server_pid = $serverPid
        tunnel_pid = 0
        watchdog_pid = 0
        local_url = $LocalMcpUrl
        public_url = ''
        public_host = ''
        cloudflared_path = $CloudflaredPath
        auth_token_file = $TokenPath
        started_at = $startedAt
        auto_stop_epoch = 0
        auto_stop_at = ''
    })

    Write-Host 'Waiting for the local MCP endpoint to complete authenticated initialize...'
    $localReady = Wait-LocalMcpEndpoint -TimeoutSeconds 30 -LauncherPid $serverLauncherPid -ServerPid $serverPid
    if (-not $localReady) {
        throw 'The local MCP endpoint did not become ready. See logs\server.stderr.log and logs\server.log.'
    }
    Write-Host "Local MCP server is ready: $LocalMcpUrl"

    if ($NoTunnel) {
        Write-Host ''
        Write-Host "Local MCP Endpoint:  $LocalMcpUrl"
        Write-Host "Bearer token file:   $TokenPath (readable by current user only)"
        Write-Host "Server PID: $serverPid (launcher $serverLauncherPid)"
        Write-Host 'Run .\test.ps1 to test the local endpoint, and .\stop.ps1 to stop the server.'
        exit 0
    }

    Write-Host 'Starting Cloudflare Quick Tunnel...'
    $tunnelInfo = Start-TunnelAndGetUrl
    $tunnelPid = [int]$tunnelInfo.Process.Id
    $publicBaseUrl = $tunnelInfo.PublicBaseUrl
    $publicHost = ([Uri]$publicBaseUrl).Host
    $publicMcpUrl = "$publicBaseUrl/mcp"
    $autoStopEpoch = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() + $AutoStopSeconds
    $autoStopIso = [DateTimeOffset]::FromUnixTimeSeconds($autoStopEpoch).UtcDateTime.ToString('o')
    Save-StateFile ([pscustomobject]@{
        run_id = $runId
        project_root = $ProjectRoot
        server_launcher_pid = $serverLauncherPid
        server_pid = $serverPid
        tunnel_pid = $tunnelPid
        watchdog_pid = 0
        local_url = $LocalMcpUrl
        public_url = $publicMcpUrl
        public_host = $publicHost
        cloudflared_path = $CloudflaredPath
        auth_token_file = $TokenPath
        started_at = $startedAt
        auto_stop_epoch = $autoStopEpoch
        auto_stop_at = $autoStopIso
    })

    Write-Host "Tunnel established: $publicMcpUrl"
    Write-Host "Restarting MCP server with trusted public host: $publicHost"
    Stop-ProjectServerProcesses -LauncherPid $serverLauncherPid -ServerPid $serverPid
    $serverLauncherPid = 0
    $serverPid = 0
    $serverInfo = Start-ProjectServer -AllowedHost "${publicHost},${publicHost}:*" -AllowedOrigin "https://$publicHost" -BearerToken $bearerToken -EnableBlenderFlag $BlenderEnabledFlag -BlenderSceneFile $ResolvedBlenderFile -BlenderExecutable $ResolvedBlenderExe -EnableAiluFlag $AiluEnabledFlag -AiluProjectPath $ResolvedAiluProject -AllowAiluWriteFlag $AiluAllowWriteFlag -AllowAiluCaptureFlag $AiluAllowCaptureFlag -AllowAiluAssetWriteFlag $AiluAllowAssetWriteFlag -EnableMultiAgentFlag $MultiAgentEnabledFlag -RequestBodyLimit $MaxBodyBytes
    $serverLauncherPid = [int]$serverInfo.LauncherPid
    $serverPid = [int]$serverInfo.ServerPid
    Save-StateFile ([pscustomobject]@{
        run_id = $runId
        project_root = $ProjectRoot
        server_launcher_pid = $serverLauncherPid
        server_pid = $serverPid
        tunnel_pid = $tunnelPid
        watchdog_pid = 0
        local_url = $LocalMcpUrl
        public_url = $publicMcpUrl
        public_host = $publicHost
        cloudflared_path = $CloudflaredPath
        auth_token_file = $TokenPath
        started_at = $startedAt
        auto_stop_epoch = $autoStopEpoch
        auto_stop_at = $autoStopIso
    })

    $localReady = Wait-LocalMcpEndpoint -TimeoutSeconds 30 -LauncherPid $serverLauncherPid -ServerPid $serverPid
    if (-not $localReady) {
        throw 'The local MCP endpoint did not become ready after applying the trusted public host.'
    }
    Write-Host 'Waiting for the public MCP endpoint to complete authenticated initialize...'
    $publicReady = Wait-PublicMcpEndpoint -Url $publicMcpUrl -TimeoutSeconds 180 -TunnelPid $tunnelPid
    if ($publicReady) {
        Write-Host "Public MCP endpoint is ready: $publicMcpUrl"
    } else {
        Write-Warning "The tunnel is running, but the public MCP probe is not ready yet. Run .\test.ps1 -Url $publicMcpUrl to diagnose."
    }

    $remainingSeconds = [int]([Math]::Max(1, $autoStopEpoch - [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()))
    $watchdogPid = Start-AutoStopWatchdog -RunId $runId -DelaySeconds $remainingSeconds
    Save-StateFile ([pscustomobject]@{
        run_id = $runId
        project_root = $ProjectRoot
        server_launcher_pid = $serverLauncherPid
        server_pid = $serverPid
        tunnel_pid = $tunnelPid
        watchdog_pid = $watchdogPid
        local_url = $LocalMcpUrl
        public_url = $publicMcpUrl
        public_host = $publicHost
        cloudflared_path = $CloudflaredPath
        auth_token_file = $TokenPath
        started_at = $startedAt
        auto_stop_epoch = $autoStopEpoch
        auto_stop_at = $autoStopIso
    })

    $autoStopLocal = [DateTimeOffset]::FromUnixTimeSeconds($autoStopEpoch).LocalDateTime.ToString('yyyy-MM-dd HH:mm:ss')
    Write-Host ''
    Write-Host "Local MCP Endpoint:  $LocalMcpUrl"
    Write-Host "Public MCP Endpoint: $publicMcpUrl"
    Write-Host "Bearer token file:   $TokenPath (readable by current user only; token is not printed or logged)"
    Write-Host "Auto stop at:        $autoStopLocal (30 minutes after tunnel start)"
    Write-Host "Server PID: $serverPid (launcher $serverLauncherPid), Tunnel PID: $tunnelPid, Watchdog PID: $watchdogPid"
    Write-Host 'Run .\stop.ps1 to stop both processes immediately.'
} catch {
    $errorMessage = $_.Exception.Message
    [Console]::Error.WriteLine("ERROR: $errorMessage")
    try {
        Stop-QuickProxyProcesses
        if ($watchdogPid -gt 0) {
            Stop-ProjectWatchdogProcess $watchdogPid
        }
        if ($tunnelPid -gt 0) {
            $tunnelInfo = Get-CimInstance Win32_Process -Filter "ProcessId=$tunnelPid" -ErrorAction SilentlyContinue
            if (Test-ProjectTunnelInfo $tunnelInfo $CloudflaredPath) {
                Stop-Process -Id $tunnelPid -Force -ErrorAction SilentlyContinue
            }
        }
        if ($serverPid -gt 0 -or $serverLauncherPid -gt 0) {
            Stop-ProjectServerProcesses -LauncherPid $serverLauncherPid -ServerPid $serverPid
        }
    } catch {
    }
    Remove-Item $StatePath -Force -ErrorAction SilentlyContinue
    Remove-Item $TokenPath -Force -ErrorAction SilentlyContinue
    Remove-Item $AgentTokensPath -Force -ErrorAction SilentlyContinue
    exit 1
}
