[CmdletBinding()]
param(
    [string]$BlenderExe = ''
)

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $ProjectRoot

$venvPython = Join-Path $ProjectRoot '.venv\Scripts\python.exe'
if (-not (Test-Path $venvPython)) {
    throw 'Virtual environment not found. Run .\setup.ps1 first.'
}
if ($BlenderExe) {
    $env:BLENDER_EXE = $BlenderExe
}

& $venvPython -u tests\m5_blender_test.py
exit $LASTEXITCODE
