[CmdletBinding()]
param(
    [string]$Editor = '',
    [string]$ProjectTemplate = ''
)

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $ProjectRoot

$venvPython = Join-Path $ProjectRoot '.venv\Scripts\python.exe'
if (-not (Test-Path $venvPython)) {
    throw 'Virtual environment not found. Run .\setup.ps1 first.'
}
if ($Editor) {
    $env:MCP_AILU_EDITOR = $Editor
}
if ($ProjectTemplate) {
    $env:MCP_AILU_PROJECT_TEMPLATE = $ProjectTemplate
}

& $venvPython -u tests\m8_multi_agent_test.py
exit $LASTEXITCODE
