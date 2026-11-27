#requires -Version 7.2
param([Parameter(Mandatory)][string] $build_tool, [Parameter(Mandatory)][string] $project_file,
    [Parameter(Mandatory)][string] $player, [Parameter(Mandatory)][string] $evidence_root,
    [Parameter(Mandatory)][string] $package_output, [string] $build_id = 's6-m2-cli')
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $evidence_root) { throw 'Choose fresh evidence root' }
$null = New-Item -ItemType Directory -Path $evidence_root
$report_path = Join-Path $evidence_root 'build-report.json'
$arguments = @('build','--project',$project_file,'--profile','windows_development','--player',$player,'--no-build-player',
    '--output',$package_output,'--report',$report_path,'--build-id',$build_id,'--events=jsonl')
$start = [Diagnostics.ProcessStartInfo]::new($build_tool)
$start.WorkingDirectory = $evidence_root
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.RedirectStandardOutput = $true
$start.RedirectStandardError = $true
foreach ($argument in $arguments) { $start.ArgumentList.Add($argument) }
$process = [Diagnostics.Process]::new()
$process.StartInfo = $start
$result = 'FAIL'
$exit_code = $null
try {
    $null = $process.Start()
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(600000)) { $process.Kill($true); $process.WaitForExit(); throw 'Owned CPU build exceeded 600 seconds' }
    $exit_code = $process.ExitCode
    [IO.File]::WriteAllText((Join-Path $evidence_root 'stdout.log'),$stdout.GetAwaiter().GetResult())
    [IO.File]::WriteAllText((Join-Path $evidence_root 'stderr.log'),$stderr.GetAwaiter().GetResult())
    if ($exit_code -ne 0) { throw "Build failed: $exit_code" }
    $report = Get-Content -Raw -LiteralPath $report_path | ConvertFrom-Json
    if (-not $report.success -or $report.exitCode -ne 0) { throw 'Report disagrees with CLI exit' }
    $source_scene = Join-Path (Split-Path $project_file -Parent) 'Assets/Scenes/saved_scene.almap'
    $published_scene = Join-Path $package_output 'Data/Project/Scenes/saved_scene.almap'
    if ((Get-FileHash -LiteralPath $source_scene).Hash -ne (Get-FileHash -LiteralPath $published_scene).Hash) { throw 'Published scene differs from saved disk version' }
    $result = 'PASS'
}
finally {
    @{ schema=1; result=$result; executable=$build_tool; arguments=$arguments; exit_code=$exit_code;
        source_snapshot='saved-files-on-disk'; player_launched=$false } | ConvertTo-Json -Depth 8 |
        Set-Content -LiteralPath (Join-Path $evidence_root 'command-result.json')
    $process.Dispose()
}
Write-Output "PASS: saved snapshot packaged without launching Player: $package_output"