#requires -Version 7.2
param([Parameter(Mandatory)][string] $executable, [Parameter(Mandatory)][string] $evidence_root)
$ErrorActionPreference = 'Stop'
$evidence_root = [IO.Path]::GetFullPath($evidence_root)
if (-not $evidence_root.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Unsafe evidence root' }
if (Test-Path -LiteralPath $evidence_root) { throw 'Choose a fresh desktop evidence directory' }
$null = New-Item -ItemType Directory -Path $evidence_root
$start = [Diagnostics.ProcessStartInfo]::new([IO.Path]::GetFullPath($executable))
$start.WorkingDirectory = $evidence_root
$start.UseShellExecute = $false
$process = [Diagnostics.Process]::Start($start)
try {
    @{ executable = $start.FileName; pid = $process.Id; utc = [DateTime]::UtcNow.ToString('o'); cwd = $evidence_root } |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $evidence_root 'desktop-start.json')
    $process.WaitForExit()
    @{ exit_code = $process.ExitCode; utc = [DateTime]::UtcNow.ToString('o') } |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $evidence_root 'desktop-exit.json')
    if ($process.ExitCode -ne 0) { throw "UI exited $($process.ExitCode)" }
}
finally {
    if (-not $process.HasExited) { $process.WaitForExit() }
    $process.Dispose()
}