[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $ProjectRoot

$venvPython = Join-Path $ProjectRoot '.venv\Scripts\python.exe'
$requirementsPath = Join-Path $ProjectRoot 'requirements.txt'

if (-not (Test-Path $venvPython)) {
    $venvCreated = $false
    $pyLauncher = Get-Command py -ErrorAction SilentlyContinue
    if ($pyLauncher) {
        & py -3.14 --version *> $null
        if ($LASTEXITCODE -eq 0) {
            & py -3.14 -m venv .venv
            $venvCreated = ($LASTEXITCODE -eq 0)
        }
    }
    if (-not $venvCreated) {
        $pythonCommand = Get-Command python -ErrorAction SilentlyContinue
        if (-not $pythonCommand) {
            throw 'Python 3.14 was not found. Install Python 3.14 first.'
        }
        & python -m venv .venv
        if ($LASTEXITCODE -ne 0) {
            throw 'Failed to create the Python virtual environment.'
        }
    }
}

& $venvPython -m pip install --disable-pip-version-check -r $requirementsPath
if ($LASTEXITCODE -ne 0) {
    throw 'Failed to install Python dependencies.'
}

New-Item -ItemType Directory -Force -Path (Join-Path $ProjectRoot 'logs'), (Join-Path $ProjectRoot 'runtime') | Out-Null

& $venvPython -c "import importlib.metadata, sys; print('Python:', sys.version.split()[0]); print('mcp:', importlib.metadata.version('mcp'))"
if ($LASTEXITCODE -ne 0) {
    throw 'Failed to verify installed dependencies.'
}

$localCloudflared = Join-Path $ProjectRoot 'tools\cloudflared.exe'
$cloudflaredCommand = Get-Command cloudflared -ErrorAction SilentlyContinue
if (-not (Test-Path $localCloudflared) -and -not $cloudflaredCommand) {
    Write-Warning 'cloudflared was not found. Place the official cloudflared.exe in tools\ or install it via winget before running start.ps1.'
}

Write-Host 'Setup complete.'
