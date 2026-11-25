param([Parameter(Mandatory)][ValidateSet('Configure','Build')][string] $action,
      [Parameter(Mandatory)][string] $evidence_root)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $evidence_root)) { New-Item -ItemType Directory -Path $evidence_root | Out-Null }
$tool = 'C:\Users\BoomBac\OneDrive\AiluEngine\Scripts\Parallel\PeripheralWorkspace.ps1'
$info = [Diagnostics.ProcessStartInfo]::new((Get-Command pwsh).Source)
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
$info.WorkingDirectory = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$expression = "& '$tool' -action $action -suite_root 'F:\AiluEngine\Parallel\ai-peripheral-dev-20261125' -task s4"
if ($action -eq 'Build') { $expression += " -targets @('AiluBuild','BuildAssetGraphSmoke')" }
foreach ($argument in @('-NoProfile', '-Command', $expression)) { $info.ArgumentList.Add($argument) }
$process = [Diagnostics.Process]::Start($info)
$stdout = $process.StandardOutput.ReadToEndAsync()
$stderr = $process.StandardError.ReadToEndAsync()
$process.WaitForExit()
$stdout.GetAwaiter().GetResult() | Set-Content -LiteralPath (Join-Path $evidence_root "$action.stdout.log") -Encoding utf8
$stderr.GetAwaiter().GetResult() | Set-Content -LiteralPath (Join-Path $evidence_root "$action.stderr.log") -Encoding utf8
$code = $process.ExitCode
@{ action = $action; exit_code = $code; command = $expression; utc = [DateTime]::UtcNow.ToString('o') } |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $evidence_root "$action.result.json") -Encoding utf8
$process.Dispose()
Get-ChildItem -LiteralPath $evidence_root -Filter "$action.*" | Select-Object Name,Length
if ($code -ne 0) { throw "$action failed: $code" }
