#requires -Version 7.2
param([Parameter(Mandatory)][string] $evidence_root, [Parameter(Mandatory)][string] $code_exe,
    [Parameter(Mandatory)][string] $app_root, [Parameter(Mandatory)][string] $hlsl_grammar)
$ErrorActionPreference = 'Stop'
$evidence_root = [IO.Path]::GetFullPath($evidence_root)
if (-not $evidence_root.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Use task evidence.' }
New-Item -ItemType Directory -Path $evidence_root -Force | Out-Null
$previous = $env:ELECTRON_RUN_AS_NODE
try {
    $env:ELECTRON_RUN_AS_NODE = '1'
    $test = Join-Path $PSScriptRoot '../../Tools/AiluShaderTools/test/highlight_grammar.js'
    $start = [Diagnostics.ProcessStartInfo]::new($code_exe)
    $start.UseShellExecute = $false; $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
    $start.WorkingDirectory = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
    $start.RedirectStandardOutput = $true; $start.RedirectStandardError = $true
    foreach ($argument in @($test, $app_root, $hlsl_grammar, $evidence_root)) { $start.ArgumentList.Add($argument) }
    $process = [Diagnostics.Process]::Start($start)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync(); $stderr = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(30000)) { $process.Kill($true); $process.WaitForExit(); throw 'Owned TextMate test timed out.' }
        $stdout.GetAwaiter().GetResult() | Set-Content -LiteralPath (Join-Path $evidence_root 'grammar.log')
        $stderr.GetAwaiter().GetResult() | Set-Content -LiteralPath (Join-Path $evidence_root 'grammar-stderr.log')
        Get-Content -LiteralPath (Join-Path $evidence_root 'grammar.log')
        if ($process.ExitCode -ne 0) { throw "TextMate test failed: $($process.ExitCode); inspect grammar-stderr.log." }
        $result = Get-Content -LiteralPath (Join-Path $evidence_root 'grammar-result.json') -Raw | ConvertFrom-Json
        if ($result.status -ne 'PASS') { throw 'TextMate test did not report PASS.' }
    } finally { if (-not $process.HasExited) { $process.Kill($true); $process.WaitForExit() }; $process.Dispose() }
} finally { $env:ELECTRON_RUN_AS_NODE = $previous }
