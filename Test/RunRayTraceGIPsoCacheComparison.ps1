param(
    [Parameter(Mandatory = $true)] [string] $TestExecutable,
    [Parameter(Mandatory = $true)] [string] $ArtifactPath,
    [Parameter(Mandatory = $true)] [string] $OutputDirectory
)

$ErrorActionPreference = 'Stop'
$test = [IO.Path]::GetFullPath($TestExecutable)
$artifact = [IO.Path]::GetFullPath($ArtifactPath)
$output = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force -Path $output | Out-Null

function Invoke-Case([string] $Name) {
    $case_output = Join-Path $output $Name
    New-Item -ItemType Directory -Force -Path $case_output | Out-Null
    $env:AILU_RAYTRACE_GI_PSO_MODE = if ($Name -eq 'no-cache') { 'no-cache' } else { 'cache' }
    $env:AILU_RAYTRACE_GI_ARTIFACT = $artifact
    $env:AILU_RAYTRACE_GI_PSO_CACHE_ROOT = Join-Path $output 'cache'
    $env:AILU_RAYTRACE_GI_PSO_REPORT = Join-Path $case_output 'report.json'
    $stdout_path = Join-Path $case_output 'stdout.log'
    $stderr_path = Join-Path $case_output 'stderr.log'
    $process = Start-Process -FilePath $test -WorkingDirectory $case_output -RedirectStandardOutput $stdout_path -RedirectStandardError $stderr_path -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "$Name failed with exit code $($process.ExitCode)" }
    $engine_log = Join-Path $case_output 'FileAppender_log.txt'
    if (-not (Test-Path -LiteralPath $engine_log)) { throw "$Name did not produce FileAppender_log.txt" }
    $matches = Select-String -Path $engine_log -Pattern 'Pipeline library' | ForEach-Object { $_.Line }
    [PSCustomObject]@{
        name = $Name
        report = Get-Content -Raw (Join-Path $case_output 'report.json') | ConvertFrom-Json
        pipeline_cache_lines = $matches
    } | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $case_output 'summary.json')
}

Invoke-Case 'no-cache'
Invoke-Case 'cache-cold'
Invoke-Case 'cache-warm'
Remove-Item Env:AILU_RAYTRACE_GI_PSO_MODE -ErrorAction SilentlyContinue
Remove-Item Env:AILU_RAYTRACE_GI_ARTIFACT -ErrorAction SilentlyContinue
Remove-Item Env:AILU_RAYTRACE_GI_PSO_CACHE_ROOT -ErrorAction SilentlyContinue
Remove-Item Env:AILU_RAYTRACE_GI_PSO_REPORT -ErrorAction SilentlyContinue
Write-Output "RayTraceGI PSO comparison completed: $output"
