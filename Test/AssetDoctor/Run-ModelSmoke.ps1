param([Parameter(Mandatory)][string] $evidence_root)
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $evidence_root) { throw 'Use a fresh evidence directory' }
New-Item -ItemType Directory -Path $evidence_root | Out-Null
$worktree = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$suite = (Resolve-Path (Join-Path $worktree '../..')).Path
$task = [IO.Path]::GetFileName($worktree)
$env:ASSET_DOCTOR_MODEL_BUILD = Join-Path $suite "build/$task/asset-doctor-model"
Push-Location $PSScriptRoot
try {
    & cmake --preset debug 2>&1 | Out-File (Join-Path $evidence_root 'configure.log') -Encoding utf8
    if ($LASTEXITCODE) { throw 'model configure failed' }
    & cmake --build --preset build-debug 2>&1 | Out-File (Join-Path $evidence_root 'build.log') -Encoding utf8
    if ($LASTEXITCODE) { throw 'model build failed' }
    & (Join-Path $env:ASSET_DOCTOR_MODEL_BUILD 'Debug/AssetDoctorModelSmoke.exe') $evidence_root 2>&1 | Tee-Object (Join-Path $evidence_root 'model.log')
    $code = $LASTEXITCODE
    @{ exit_code = $code; build = $env:ASSET_DOCTOR_MODEL_BUILD; utc = [DateTime]::UtcNow.ToString('o') } |
        ConvertTo-Json | Set-Content (Join-Path $evidence_root 'result.json') -Encoding utf8
    if ($code) { throw 'model smoke failed' }
} finally { Pop-Location }
