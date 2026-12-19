[CmdletBinding()]
param(
    [string]$Url = 'http://127.0.0.1:8765/mcp',
    [string]$TokenFile = '',
    [switch]$Probe,
    [double]$Timeout = 0
)

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $ProjectRoot

$venvPython = Join-Path $ProjectRoot '.venv\Scripts\python.exe'
$testClient = Join-Path $ProjectRoot 'test_client.py'
if (-not (Test-Path $venvPython)) {
    throw 'Virtual environment not found. Run .\setup.ps1 first.'
}

$clientArgs = @($testClient, '--url', $Url)
if ($TokenFile) {
    $clientArgs += @('--token-file', $TokenFile)
}
if ($Probe) {
    $clientArgs += '--probe'
}
if ($Timeout -gt 0) {
    $clientArgs += @('--timeout', [string]$Timeout)
}

& $venvPython @clientArgs
exit $LASTEXITCODE
