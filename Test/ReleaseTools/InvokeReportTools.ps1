#requires -Version 7.2
param([Parameter(Mandatory)][string] $tool_dll, [Parameter(Mandatory)][string] $test_data,
    [Parameter(Mandatory)][string] $producer_report, [Parameter(Mandatory)][string] $evidence_root)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
if (Test-Path -LiteralPath $evidence_root) { throw 'Choose fresh evidence root' }
if (-not [IO.Path]::GetFullPath($evidence_root).StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Unsafe evidence root' }
$null = New-Item -ItemType Directory -Path $evidence_root
$commands = [Collections.Generic.List[object]]::new()
function Run([string] $name, [string[]] $arguments, [int] $expected) {
    & dotnet $tool_dll @arguments 2>&1 | Set-Content -LiteralPath (Join-Path $evidence_root "$name.log")
    $exit_code = $LASTEXITCODE
    $commands.Add(@{ tool = $tool_dll; arguments = $arguments; exit_code = $exit_code; expected_exit = $expected })
    if ($exit_code -ne $expected) { throw "$name exited $exit_code (expected $expected)" }
}
$result = 'FAIL'
try {
    $history = @(Get-ChildItem -LiteralPath (Join-Path $test_data 'history') -File -Filter '*.json')
    $before = $history | Where-Object { (Get-Content -Raw -LiteralPath $_.FullName | ConvertFrom-Json).build_id -eq 'alpha' } | Select-Object -First 1
    $after = $history | Where-Object { (Get-Content -Raw -LiteralPath $_.FullName | ConvertFrom-Json).build_id -eq 'bravo' } | Select-Object -First 1
    if (-not $before -or -not $after) { throw 'Missing strict fixture summaries' }
    Run 'summary' @('summary', $producer_report, (Join-Path $evidence_root 'summary.json')) 0
    Run 'compare' @('compare', $before.FullName, $after.FullName, (Join-Path $evidence_root 'comparison.json')) 0
    Run 'history' @('history', $producer_report, (Join-Path $evidence_root 'history')) 0
    Run 'history-repeat' @('history', $producer_report, (Join-Path $evidence_root 'history')) 0
    Run 'corrupt-json' @('summary', (Join-Path $test_data 'broken.json'), (Join-Path $evidence_root 'invalid.json')) 2
    Run 'no-overwrite' @('summary', $producer_report, (Join-Path $evidence_root 'summary.json')) 2
    Run 'empty-arguments' @('compare') 2
    if (@(Get-ChildItem -LiteralPath (Join-Path $evidence_root 'history') -File).Count -ne 1) { throw 'History repeat created duplicate' }
    if ((Get-Content -Raw -LiteralPath (Join-Path $evidence_root 'comparison.json') | ConvertFrom-Json).physical_package_bytes_delta -ne 2) {
        throw 'CLI comparison differs from fixture oracle'
    }
    $result = 'PASS'
}
finally {
    @{ schema = 1; result = $result; commands = $commands } | ConvertTo-Json -Depth 10 |
        Set-Content -LiteralPath (Join-Path $evidence_root 'cli-result.json')
}
Write-Output "PASS: $($commands.Count) CLI executions"