param(
    [Parameter(Mandatory)][string]$EditorExecutable,
    [Parameter(Mandatory)][string]$SceneFixtureRoot,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateSet('Normal', 'MissingRuntime', 'EvaluateFailure')][string]$Scenario = 'Normal',
    [string]$DriverFile = 'StreamlineM2EditorAcceptance.mjs',
    [ValidateSet('None', 'PIX')][string]$CaptureBackend = 'None',
    [ValidateSet('Normal', 'AlphaTest', 'WaterGrass')][string]$MaterialFixture = 'Normal',
    [switch]$GpuValidation,
    [switch]$EnableDred,
    [switch]$DisableGraphicsJobs,
    [string]$PixToolExecutable = '',
    [string]$ProjectPrepareScript = '',
    [string]$DockLayoutFile = ''
)
$ErrorActionPreference = 'Stop'
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_path.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Use the F: test artifact root.' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh output directory.' }
$editor_path = (Resolve-Path -LiteralPath $EditorExecutable).Path
if ($Scenario -eq 'MissingRuntime') {
    $package_path = $output_path + '-missing-runtime-package'
    if (Test-Path -LiteralPath $package_path) { throw 'Use a fresh missing-runtime package directory.' }
    New-Item -ItemType Directory -Path $package_path | Out-Null
    Copy-Item -LiteralPath $editor_path -Destination (Join-Path $package_path 'Editor.exe')
    $source_path = Split-Path -Parent $editor_path
    Get-ChildItem -LiteralPath $source_path -File -Filter '*.dll' | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $package_path $_.Name)
    }
    $editor_path = Join-Path $package_path 'Editor.exe'
}
$environment_names = @('AILU_DLSS_DISPATCH_DIAGNOSTICS', 'AILU_DLSS_INJECT_EVALUATE_FAILURE', 'AILU_STREAMLINE_ACCEPTANCE_SCENARIO')
$original_environment = @{}
foreach ($name in $environment_names) { $original_environment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process') }
try {
    $env:AILU_DLSS_DISPATCH_DIAGNOSTICS = '1'
    $env:AILU_STREAMLINE_ACCEPTANCE_SCENARIO = $Scenario
    $env:AILU_DLSS_INJECT_EVALUATE_FAILURE = if ($Scenario -eq 'EvaluateFailure') { '1' } else { $null }
    & (Join-Path $PSScriptRoot 'RunFsrM2EditorAcceptance.ps1') -EditorExecutable $editor_path -SceneFixtureRoot $SceneFixtureRoot `
        -OutputDirectory $output_path -DriverFile $DriverFile -GpuValidation:$GpuValidation `
        -ThreadedRendering -DockLayoutFile $DockLayoutFile -CaptureBackend $CaptureBackend -MaterialFixture $MaterialFixture `
        -EnableDred:$EnableDred -DisableGraphicsJobs:$DisableGraphicsJobs -ProjectPrepareScript $ProjectPrepareScript -PixToolExecutable $PixToolExecutable
} finally {
    foreach ($name in $environment_names) { [Environment]::SetEnvironmentVariable($name, $original_environment[$name], 'Process') }
}
