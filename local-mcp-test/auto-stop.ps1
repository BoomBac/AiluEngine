[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$ProjectRoot,
    [Parameter(Mandatory = $true)]
    [string]$RunId,
    [int]$DelaySeconds = 1800
)

$ErrorActionPreference = 'SilentlyContinue'
if ($DelaySeconds -gt 0) {
    Start-Sleep -Seconds $DelaySeconds
}

$statePath = Join-Path (Join-Path $ProjectRoot 'runtime') 'state.json'
if (-not (Test-Path $statePath)) {
    exit 0
}

try {
    $state = Get-Content $statePath -Raw | ConvertFrom-Json
} catch {
    exit 0
}

if ([string]$state.run_id -ne $RunId) {
    exit 0
}

$stopScript = Join-Path $ProjectRoot 'stop.ps1'
if (Test-Path $stopScript) {
    & $stopScript
}
