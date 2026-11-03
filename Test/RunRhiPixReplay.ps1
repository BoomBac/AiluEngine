param(
    [Parameter(Mandatory)][string]$PixTool,
    [Parameter(Mandatory)][string]$CaptureFile,
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_path.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Use the F: test artifact root.' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh replay output directory.' }
$capture_path = (Resolve-Path -LiteralPath $CaptureFile).Path
$pix_path = (Resolve-Path -LiteralPath $PixTool).Path
New-Item -ItemType Directory -Path $output_path | Out-Null
$arguments = @('--log=off', 'open-capture', $capture_path, 'save-event-list', (Join-Path $output_path 'events.csv'), 'perform-single-playback')
& $pix_path @arguments *> (Join-Path $output_path 'replay.log')
$replay_exit = $LASTEXITCODE
@{ExitCode=$replay_exit; Capture=$capture_path; CaptureSHA256=(Get-FileHash -LiteralPath $capture_path).Hash;
    PixTool=$pix_path; PixToolSHA256=(Get-FileHash -LiteralPath $pix_path).Hash; Arguments=$arguments} |
    ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $output_path 'run-summary.json') -Encoding utf8
Get-Content -LiteralPath (Join-Path $output_path 'replay.log') -Tail 8
exit $replay_exit
