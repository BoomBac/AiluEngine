param([Parameter(Mandatory)][string] $evidence_root,
      [Parameter(Mandatory)][string] $python)
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $evidence_root) { throw 'Acceptance evidence directory already exists; choose a new run' }
New-Item -ItemType Directory -Path $evidence_root | Out-Null
$env:AILU_ASSET_DOCTOR_EVIDENCE = $evidence_root
$env:PYTHONDONTWRITEBYTECODE = '1'
& $python -B (Join-Path $PSScriptRoot 'test_asset_doctor.py') 2>&1 | Tee-Object -FilePath (Join-Path $evidence_root 'acceptance.log')
$code = $LASTEXITCODE
@{ exit_code = $code; python = $python; test = 'Test/AssetDoctor/test_asset_doctor.py'; utc = [DateTime]::UtcNow.ToString('o') } |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $evidence_root 'result.json') -Encoding utf8
if ($code -ne 0) { throw "Asset Doctor acceptance failed: $code" }
