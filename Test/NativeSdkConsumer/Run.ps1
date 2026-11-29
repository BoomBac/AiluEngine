param(
    [Parameter(Mandatory = $true)][string]$ArtifactRoot,
    [Parameter(Mandatory = $true)][string]$EngineResRoot,
    [Parameter(Mandatory = $true)][string]$RuntimeDirectory,
    [switch]$Audio,
    [switch]$Graphics
)
$ErrorActionPreference = 'Stop'
$artifact_root = [IO.Path]::GetFullPath($ArtifactRoot)
if (-not $artifact_root.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'ArtifactRoot must be a task directory under F:\AiluEngine\TestArtifacts'
}
$consumer = Join-Path $artifact_root 'build/Debug/NativeSdkConsumer.exe'
if (-not (Test-Path -LiteralPath $consumer)) { throw "Build the independent consumer first: $consumer" }
$binary_dir = Split-Path $consumer
foreach ($dependency in @('libfbxsdk.dll', 'dxcompiler.dll', 'dxil.dll', 'WinPixEventRuntime.dll')) {
    Copy-Item -LiteralPath (Join-Path $RuntimeDirectory $dependency) -Destination $binary_dir -Force
}
$run_root = Join-Path $artifact_root ('run-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
New-Item -ItemType Directory -Path $run_root -Force | Out-Null
@('NativeSdkConsumer.exe', 'Engine_d.dll', 'Engine_d.pdb') | ForEach-Object {
    $suite_file = Join-Path $binary_dir $_
    if (Test-Path -LiteralPath $suite_file) { Get-FileHash -LiteralPath $suite_file -Algorithm SHA256 }
} | Select-Object Path, Algorithm, Hash | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $run_root 'suite-hashes.json') -Encoding utf8
$database = Join-Path $EngineResRoot 'assetdb.alasset'
$database_before = (Get-FileHash -LiteralPath $database -Algorithm SHA256).Hash
$source_before = @(Get-ChildItem -LiteralPath $EngineResRoot -Recurse -File | ForEach-Object { $_.FullName })
$cases = @(
    @{ name = 'cpu'; mode = ''; expected = 0 },
    @{ name = 'exception'; mode = '--throw'; expected = 3 },
    @{ name = 'assertion'; mode = '--fatal-assert'; expected = -1 },
    @{ name = 'symbols'; mode = '--symbols'; expected = 0 }
)
if ($Audio) { $cases += @{ name = 'audio'; mode = '--audio'; expected = 0 } }
if ($Graphics) { $cases += @{ name = 'graphics'; mode = '--graphics'; expected = 0 } }
$results = @()
foreach ($case in $cases) {
    $case_root = Join-Path $run_root $case.name
    New-Item -ItemType Directory -Path $case_root -Force | Out-Null
    $arguments = @(('"' + $case_root + '"'), ('"' + [IO.Path]::GetFullPath($EngineResRoot) + '"'))
    if ($case.mode) { $arguments += $case.mode }
    $stdout = Join-Path $case_root 'stdout.log'
    $stderr = Join-Path $case_root 'stderr.log'
    $process = Start-Process -FilePath $consumer -ArgumentList $arguments -WorkingDirectory $case_root -WindowStyle Hidden `
        -RedirectStandardOutput $stdout -RedirectStandardError $stderr -PassThru
    $deadline = [DateTime]::UtcNow.AddSeconds(240)
    while (-not $process.WaitForExit(1000)) {
        if ([DateTime]::UtcNow -gt $deadline) {
            Stop-Process -Id $process.Id -Force
            throw "Consumer timed out: $($case.name)"
        }
    }
    $process.WaitForExit()
    $exit_code = $process.ExitCode
    $log_path = Join-Path $case_root 'FileAppender_log.txt'
    $log = if (Test-Path -LiteralPath $log_path) { Get-Content -LiteralPath $log_path -Raw } else { '' }
    $passed = if ($case.expected -eq -1) { $exit_code -ne 0 } else { $exit_code -eq $case.expected }
    if ($case.name -in @('assertion', 'exception')) {
        $passed = $passed -and ($log -match 'SDK diagnostic tail marker') -and ($log -match '#\d{2}')
        if ($case.name -eq 'assertion') { $passed = $passed -and ($log -match 'SDK intentional fatal assertion') }
        else { $passed = $passed -and ($log -match 'SDK intentional host exception') }
    }
    if ($case.name -eq 'audio') {
        $passed = $passed -and ($log -match 'miniaudio backend initialized') -and ($log -notmatch 'using NullAudioBackend')
    }
    if ($case.name -eq 'symbols') {
        $symbol_output = Get-Content -LiteralPath $stdout -Raw
        $passed = $passed -and ($symbol_output -match 'dedicated=1 SymInitialize=1 error=0') -and ($symbol_output -match 'name=.*ProbeSymbols')
    }
    $results += [pscustomobject]@{
        case = $case.name
        passed = [bool]$passed
        exitCode = $exit_code
        symbolizedStack = [bool]($log -match 'Ailu::StackTrace::Capture')
        artifactRoot = $case_root
    }
}
$source_after = @(Get-ChildItem -LiteralPath $EngineResRoot -Recurse -File | ForEach-Object { $_.FullName })
$database_unchanged = $database_before -eq (Get-FileHash -LiteralPath $database -Algorithm SHA256).Hash
$new_source_files = @($source_after | Where-Object { $_ -notin $source_before })
$report = [pscustomobject]@{
    engineDatabaseUnchanged = $database_unchanged
    newEngineSourceFiles = $new_source_files
    cases = $results
    passed = $database_unchanged -and $new_source_files.Count -eq 0 -and @($results | Where-Object { -not $_.passed }).Count -eq 0
}
$report | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $run_root 'result.json') -Encoding utf8
$results | Format-Table case, passed, exitCode
Write-Output "Evidence: $run_root"
if (-not $report.passed) { exit 1 }
